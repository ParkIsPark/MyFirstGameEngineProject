# Plan 10 (Unreal-order lighting) Implementation Plan

> **For agentic workers:** Execute task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking. You never dispatch subagents or other workers.

**Goal:** Replace `RasterLighting → RayEffects → Composite` in the deferred Phong graph with Unreal-style stages that accumulate directly into `SceneColorHDR`: `RenderDiffuseIndirect → RenderLights (per light: ShadowMask → LightPass) → RenderReflections`, then the existing EditorGrid/Present (plan 9 replaces Present later).

**Architecture:** Each stage is one function in `Engine/Render/FSceneRenderer.cpp` that adds RDG passes. The first writer of `SceneColorHDR` clears it; later stages load and add with fixed-function additive blending. Ray work is split by use: shadow masks inside `RenderLights`, GI inside `RenderDiffuseIndirect`, reflections inside `RenderReflections`. The ray backend, `FRaySceneCache` and `URayEffectsReconstruction` are reused; only call sites move.

**Tech Stack:** C++17 Win32, VS2022 MSBuild, Vulkan (default) + deprecated GL, GLSL in `Shaders/Vulkan` (set/binding assigned by `Scripts/CompileVulkanShaders.ps1`), GL shader strings in `Engine/Render/Shaders/`.

**Spec:** `docs/superpowers/specs/engine-refactor/15-unreal-lighting-order.md` (binding). Decision rows in `00-index.md` dated 2026-12-12 (plan 10, four stages with shadows inside `RenderLights`). Where the spec is silent, read and follow Unreal (`DeferredShadingRenderer.cpp:1724`, `LightRendering.cpp` 630 / 1953–2490 / 2654–3000, `IndirectLightRendering.cpp`), source at `C:\Users\kk409\Documents\Unreal_SourceCode\UnrealEngine` (read-only).

## Global Constraints

- RT off contract: with ray effects off, no ray backend initialization, allocation, upload, draw, dispatch or synchronization.
- RT off image must not change: Vulkan and GL final captures of the fixed comparison scenes equal the baseline captures taken on commit `450734b` (same tolerance the existing comparison scripts use).
- Forward (Flat/Gouraud) graph is out of scope and must not change.
- Hardware primary visibility stays mandatory; opaque BasePass keeps equal depth without depth writes.
- New engine sources/headers go into all six project/filter files (root Engine, Test, Template `.vcxproj` + `.filters`).
- Serial MSBuild with `$env:_CL_='/FS'`, `/m:1 /nr:false`, Debug Win32. Shaders compile at runtime, so a C++ build alone is not verification.
- Do not commit executables, objects, captures, generated projects, `.spv`, `imgui.ini`, `demo_cube.obj`, `docs/index.bleve/`.
- Commit messages contain no model identifiers.

## Review Focus

1. Additive ordering: RT on output after L3 must match the old Composite formula `emissive + optical.a·(ambient or GI + direct) + optical.rgb` (`Shaders/Vulkan/Composite.frag.glsl:28,30`). Check algebra first, then measure image difference.
2. `GI_ON`: when GI is on, environment ambient is not added (10-batch rule, mirrors Lumen owning sky diffuse).
3. Lights without a shadow: only the first visible PointLight has a cube shadow today; other lights add without a mask.
4. Ray failure fallback: a latched ray failure must fall back to the raster shadow map and environment ambient in the same frame, without an exception.
5. Editor viewport texture and game window both still present correctly (TextureViewport ends in ShaderRead).

---

### Task L1: RT-off path without Composite

**Owner:** Codex terra (wiring; result checkable by capture).

**Files:** `Engine/Render/FSceneRenderer.cpp`, `Engine/Render/URasterLightingPass.*`, `Engine/Render/UHybridPresentationPass.*` (Composite stays only for RT on), `Shaders/Vulkan/RasterLighting*.glsl` and new light/ambient shaders as needed, matching GL strings, project files if new files.

- [ ] Write `RenderDiffuseIndirect` (RT off: environment ambient + emissive into `SceneColorHDR`, Clear+Store) and `RenderLights` (shadow-map-masked direct light added with blend One/One, Load+Store).
- [ ] When ray effects are off, the graph registers neither `LightingDirect` nor `Composite`; RT on keeps today's path untouched in this task.
- [ ] Build, run `Test/RunStandaloneTests.ps1`, `Test/RunVulkanSmoke.ps1`, the GL real gates listed in README, and compare RT-off final captures to the baseline.
- [ ] Commit.

### Task L2: RT shadows as per-light masks

**Owner:** Codex Astra (first Astra use; usage compared with Sol per the user's instruction) with Fable advice at the design point.

- [ ] Inside `RenderLights`, for the shadowed light, build a ShadowMask texture from either the shadow-map projection or the RT shadow ray pass (+ its denoise), then the LightPass reads the mask. RT shadows remove the need for the unshadowed direct texture.
- [ ] RT off output unchanged; RT shadows on compared to baseline RT captures (`Test/RunRHIRayComparison.ps1`).
- [ ] Commit.

### Task L3: GI and reflections as their own stages, Composite removed

**Owner:** Codex Astra (or Sol if the L2 comparison favours Sol), Fable advice on blend equivalence.

- [ ] RT GI (+denoise) moves into `RenderDiffuseIndirect`; RT reflections into `RenderReflections` with blend `src=One, dst=SrcAlpha` from `vec4(optical.rgb, optical.a)`, or Unreal's equation if it differs.
- [ ] Delete `Composite` pass, shader and `LightingDirect`; graph dump has no `Composite` for deferred Phong.
- [ ] RT on captures compared with baseline; differences measured and a tolerance recorded if not identical.
- [ ] Commit.

## Review bundles

- Bundle A = L1. Bundle B = L2 + L3. Formal review: Gemini Neon (Sol if Neon is still rate-limited). Recheck: Neon + Sol.

## Resources

- `build:MyFirstGameEngineProject` lock for every build and gate run (gates use the GPU). Workers acquire it themselves.
- No local LLMs (user rule: only on explicit user request).
