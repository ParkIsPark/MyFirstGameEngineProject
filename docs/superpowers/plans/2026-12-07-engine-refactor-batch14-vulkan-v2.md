# Batch 14 — GL clip-space correction + Vulkan V2 (shaders, PSO, first cube) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make GL and Vulkan share one projection convention, build SPIR-V at build time with a reflection table, and draw the same asymmetric cube scene on both backends with a measured numeric match.

**Architecture:**
- Bundle S (GL only): the FCG projection stays; one function builds ViewProjection as `ClipSpaceCorrection() * P * V`. The GL correction absorbs today's shader sign handling (`clip = -P*V*world; clip.z = -clip.z`), so shaders and CPU copies (frustum culling) stop flipping signs. GL output must be unchanged.
- Bundle T (Vulkan): Vulkan GLSL 450 sources live as files; an MSBuild step runs SDK `glslc` per stage and per permutation into build output; SPIRV-Reflect builds a name → (set, binding, kind) table and the push-constant member offsets. `FVulkanDevice` now derives from `FRHIDevice`, creates pipelines from SPIR-V through a PSO cache (07 ③-6) and minimal vertex/index buffers (staging copy). A comparison mode draws the same scene on GL and Vulkan and measures the difference.

**Tech Stack:** C++17, Vulkan 1.3 via volk, SDK `glslc` (build time only), SPIRV-Reflect (vendored), GLSL 330 (GL) / 450 (Vulkan), stb_image_write.

**Spec:** `docs/superpowers/specs/engine-refactor/10-vulkan-migration.md` (V2, shader pipeline, coordinate convention, verification), `07-rhi.md` ③-6 and ③-8, `06-render-graph.md` (parameter name → slot), `00-index.md` (2026-12-04 reflection and "method B" auto-binding decisions; batch 13 row).

**Out of scope:** porting the real renderer passes and their shaders to Vulkan (V3/V4), textures/descriptors beyond what the test scene needs, ImGui (V5), ray backends (V6), the general readback API (V7).

## Global Constraints

- GL default rendering must stay visually identical after bundle S: compare before/after captures of the reference scenes (cube, overlapping cubes, negative-scale + two-sided, Flat/Gouraud/Phong, shadows, HDR env, RT on) — expected pixel-identical; any difference is a finding.
- FCG `MakeProjFCG` and its signed-negative near/far stay as they are (root CLAUDE.md).
- `FRHIDevice::ClipSpaceCorrection()` is the only place backend clip differences live. Vulkan: GL correction followed by `z' = (z + w) / 2`; y is flipped by a negative-height viewport, not by the matrix. Depth compare stays LESS with clear 1.0; no reverse Z.
- Vulkan shaders declare `set` only; `binding` comes from glslc auto-binding (`-fauto-bind-uniforms -fauto-map-locations`) and is read back through reflection (user decision "방법 B"). If cross-stage probing shows a block shared by both stages can get different bindings, stop and report (the controller tells the user and records the fallback).
- Per-permutation SPIR-V: each boolean permutation bit combination compiles separately with `-D<NAME>=0/1`; the PSO key includes the permutation id.
- `.spv` files are build output (`bin/Shaders/`), never committed; `Template/Package.ps1` ships them. If glslc is missing at build time, the GL build still succeeds, the Vulkan backend reports "SPIR-V missing" and falls back to GL.
- PSO cache key: shader name + permutation, vertex layout, depth/blend state, attachment formats. Cull mode is dynamic state (`vkCmdSetCullMode`), not in the key. `VkPipelineCache` is saved to disk under `Saved/` (gitignored).
- Validation messages 0 on every Vulkan run, with the batch 13 negative control passing first.
- Both `r.RenderThread=1` and `=0`.
- New files in all six project/filter files. Serial MSBuild with `_CL_=/FS`. Locks: `build:myfirstgameengineproject`, `file:myfirstgameengineproject-vcxproj`, `screen` when a window must be visible. Workers do not commit.

## Rulings

1. **GL correction matrix:** `C_gl = diag(-1, -1, 1, -1)` reproduces `-P` followed by `z = -z` (x, y, w negated by `-P`; z negated twice). The worker verifies this algebraically and by identical captures, and removes every shader/CPU sign flip that consumed the old convention.
2. **`FRHIDevice` reshape:** `FVulkanDevice : FRHIDevice`. GL-shaped methods stay on the interface with Vulkan meanings: `DrainErrors` → new validation messages since the last call, `ContextGeneration` → device generation (bumped on device re-creation), `GeometryLimits` → push-constant bytes / 4 and `maxPerStageDescriptorSamplers`. Unimplemented Vulkan methods (textures, anisotropy) return failure with a message until V3. Cost if wrong: one more interface split in V3.
3. **Pipeline description:** `FRHIGraphicsPipelineDesc` gains `const char* shaderName` (Vulkan loads `bin/Shaders/<name>.p<permutation>.<stage>.spv`); GL keeps using the GLSL source fields. Vulkan `UniformLocation(name)` returns the push-constant byte offset of that member (reflection), and `SetUniform(location, …)` writes push constants; names not in the push-constant block return -1. Descriptor-backed uniforms come in V3.
4. **Comparison measure:** RGBA8 captures from both backends at the same size; metrics = mean absolute difference per channel and the ratio of pixels differing by more than 8/255. Depth is compared by a second run whose fragment shader writes linearized depth to colour on both backends. The thresholds are set from this batch's measurement (with headroom) and written into `docs/rendering/vulkan-notes.md` and spec 10's verification section.

## Review Focus

1. A consumer of the old sign convention that bundle S missed (ray-effects shaders, shadow projection, depth reconstruction, CPU frustum culling, picking) — shows up only in some scenes.
2. Winding/culling after the y-flip by negative viewport: back-face culling must cull the same faces on both backends, including a negative-scale actor.
3. Build step robustness: incremental builds recompile only changed shaders; a missing SDK does not break the GL build; Package.ps1 includes the `.spv`.
4. PSO cache: same desc twice → one pipeline; a different permutation → a different pipeline; disk cache survives restart.
5. Shutdown/resize with pipelines and buffers alive (deferred destruction after the slot fence).

## Bundles and parallelism

| Bundle | Task | Worker | Files (owned) | Parallel |
|---|---|---|---|---|
| S | 1 GL clip-space correction | W-U | `Engine/Render/**` (shaders, FSceneRenderer, FRenderScene, UHardwareRasterizer, ray effects), `Engine/Rasterizer/FTransform.*` (read; add nothing unless needed), `Engine/RHI/FRHIDevice.h` + `Engine/RHI/OpenGL/FOpenGLDevice.*` (ClipSpaceCorrection only), GL before/after captures | with Task 2 |
| T | 2 SPIR-V build step + reflection + cross-stage probe | W-R | `Shaders/Vulkan/*.glsl` (new), `Scripts/CompileVulkanShaders.ps1` (new), MSBuild hook in the six project files, `Template/Package.ps1`, `Engine/RHI/Vulkan/FVulkanShader.*` (new: load + reflect), `.gitignore` | with Task 1 |
| T | 3 Vulkan PSO cache, buffers, command list, GL/Vulkan cube comparison | W-R | `Engine/RHI/Vulkan/**`, `Engine/RHI/FRHIDevice.h`, `Engine/RHI/RHIResources.h`, `Engine/Framework/Engine.*`, `Test/main.cpp`, `Test/RunVulkanSmoke.ps1`, docs | after 1 and 2 |

Review: bundle S after Task 1; bundle T after Task 3 (Task 2 folded into T).

---

### Task 1: GL clip-space correction

**Interfaces:**
- Produces: `virtual glm::mat4 FRHIDevice::ClipSpaceCorrection() const = 0;` (GL returns Ruling 1's matrix); the single ViewProjection builder used by the scene renderer and CPU culling.

- [ ] **Step 1:** Capture the reference scenes on GL before any change (existing screenshot/test-image route), both render-thread modes for one scene.
- [ ] **Step 2:** Grep every consumer of projection/clip conventions (`uProjection`, `projectionMatrix`, `MakeProjFCG`, `clip.z`, depth reconstruction, shadow matrices, ray-effects shaders, `FRenderScene` culling) and list them in the report.
- [ ] **Step 3:** Introduce `ClipSpaceCorrection`, build ViewProjection through it in one function, drop the shader sign handling and the CPU `-P`/`z = -z` copies.
- [ ] **Step 4:** Re-capture; compare pixel-exact with Step 1. Run standalone 45/45, packaging 19/19, real-GL gates.

### Task 2: SPIR-V build step, reflection and cross-stage probe

**Interfaces:**
- Produces: `bin/Shaders/<name>.p<perm>.<vert|frag>.spv`; `struct FVulkanShaderReflection { std::vector<FVulkanBindingInfo> bindings; std::vector<FVulkanPushConstantMember> pushConstants; uint32_t pushConstantSize; }` with name/set/binding/descriptorType and name/offset/size; `bool LoadVulkanShader(const std::string& name, uint32_t permutation, FVulkanShaderModuleSet& out, std::string& err)`.

- [ ] **Step 1:** Cross-stage probe first: a VS and FS that both use a set-0 UBO but declare different subsets of set-0 resources; compile each stage separately with auto-binding; record whether the shared block gets the same binding in both. If not, stop and report (Global Constraints).
- [ ] **Step 2:** `Scripts/CompileVulkanShaders.ps1` (finds glslc via `VULKAN_SDK` or PATH; compiles each `Shaders/Vulkan/<name>.<stage>.glsl` for each permutation listed in a small manifest; skips unchanged by timestamp/hash) and an MSBuild pre-build hook in the six project files that calls it and only warns when glslc is absent.
- [ ] **Step 3:** The cube test shaders (`Shaders/Vulkan/TestCube.vert.glsl`/`.frag.glsl`): position + per-vertex colour, push constants `mat4 uViewProj; mat4 uModel;`, permutation `DEPTH_AS_COLOR`.
- [ ] **Step 4:** `FVulkanShader` loads modules and fills the reflection table with SPIRV-Reflect. `Package.ps1` copies `bin/Shaders`. `.gitignore` covers generated `.spv`.

### Task 3: Vulkan PSO cache, buffers, command list and the cube comparison

**Interfaces:**
- Consumes: Task 1 `ClipSpaceCorrection`, Task 2 shader loading/reflection.
- Produces: `FVulkanDevice : FRHIDevice` per Ruling 2; `FVulkanGraphicsPipeline`, `FVulkanBuffer` (staging → DEVICE_LOCAL, staging freed after the slot fence), `FVulkanCommandList : FRHICommandList` (render pass on the swapchain or an offscreen colour+depth target, pipeline, vertex/index input, push constants, draw, dynamic cull mode, negative-height viewport); `FRHIGraphicsPipelineDesc::shaderName`.

- [ ] **Step 1:** Implement Ruling 2 and 3; PSO cache with disk `VkPipelineCache`.
- [ ] **Step 2:** Depth attachment `D32_SFLOAT` for the offscreen target; swapchain path unchanged.
- [ ] **Step 3:** `Test.exe --rhi-cube-compare` renders on GL then on Vulkan (separate process runs, same window size and camera) a fixed scene: two overlapping cubes, one off-centre and rotated, per-face colours, back-face culling on, plus one negative-scale cube. Each backend writes `colour.png` and `depth.png` (DEPTH_AS_COLOR permutation; GL uses an equivalent GLSL 330 shader through the existing GL RHI).
- [ ] **Step 4:** A small compare step (in Test.exe or the gate script) prints Ruling 4 metrics; record them and the chosen thresholds.
- [ ] **Step 5:** `RunVulkanSmoke.ps1` keeps the batch 13 checks and adds the comparison for render thread On/Off and NVIDIA/AMD; validation 0 after the negative control.
- [ ] **Step 6:** Standalone 45/45, packaging 19/19, real-GL gates. Evidence PNGs (both backends, colour and depth, plus a diff image) go to the SDD folder for the controller to view.
