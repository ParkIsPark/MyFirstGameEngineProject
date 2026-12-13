# Plan 7 (hardware tessellation, BVH, GPU picking, translucency, culling) Implementation Plan

> **For agentic workers:** Execute task-by-task. Steps use checkbox (`- [ ]`) syntax. You never dispatch subagents or other workers.

**Goal:** Displacement-mapped hardware tessellation in the depth/shadow/base passes, GPU click selection from the Identity G-buffer, a forward translucency pass, distance and shadow culling, and a proper Vulkan ray BVH that uses baked displaced meshes.

**Architecture:**
- The pass order stays as it is after plan 10: BasePass with PrePass, then ray effects, then ShadowDepth, ShadowProjection, indirect lighting, lights and reflections. The new translucency pass goes after reflections, then the editor grid, then post-processing.
- Tessellation is a pipeline variant on ShadowDepth, DepthPrePass and BasePass. All three share one TCS/TES with `invariant gl_Position`.
- The ray tracing path sees displaced geometry as a baked mesh. The bake uses the TES displacement formula and the same height sampling.

**Tech Stack:** C++17 Win32 VS2022, Vulkan (default) plus deprecated GL (GL 4.0+ tessellation where available), GLSL tesc/tese through `Scripts/CompileVulkanShaders.ps1` and `RemapVulkanBindings.cpp`.

**Spec:** `docs/superpowers/specs/engine-refactor/12-hardware-tessellation-displacement.md` (binding). Decision rows are in `00-index.md` (2026-12-12, "계획 7 수정"). The spec's pass-order line predates plan 10, so read it against the current graph in `15-unreal-lighting-order.md`.

## Global Constraints

- **Tessellation level:**
  - Per edge, the level is the projected edge length ÷ 8 px.
  - The inner level is the max of the outer levels.
  - Cull off-screen and back-facing patches at level 0 after accounting for the displacement bound.
  - Use `fractional_even_spacing`.
  - Shadow passes share the camera edge levels and mip footprint, with light-space culling and depth output.
  - PrePass and BasePass must compute identical levels and positions (same code, same inputs, `invariant`).
- **Displacement:**
  - Formula: `(h − Center) · Magnitude` along the normal. Defaults are Magnitude 4.0 and Center 0.5.
  - Read the height with `textureLod` in the TES, with the mip chosen from the sub-triangle's screen size.
  - Bind the displacement texture to the TES.
- **Untessellated materials:** a material with tessellation off renders byte-identically to today (P0b/P3/P4/plan-9 references).
- **RT-off contract:** unchanged. The bake and BVH work happen only when RT is on.
- **Click selection:** an empty-space click clears the selection (user-confirmed).
- **Translucency:**
  - The pass draws after RenderReflections and before EditorGrid and post-processing.
  - Sort back to front.
  - Shade in the FS with the active shading model (Phong, or PBR in PBR mode).
  - Blend alpha; depth test on, depth write off.
  - RT clear glass keeps its G-buffer path.
- **Culling:**
  - Add `MaxDrawDistance` (0 = unlimited).
  - Shadow culling skips casters outside the light radius, outside the cube-face or sun frustum, and those flagged "does not cast shadow".
  - Displaced bounds are expanded by Magnitude.
- **Build and project rules:**
  - Register new files in all six project/filter files.
  - Build serially: `$env:_CL_='/FS'`, `/m:1 /nr:false`, Debug Win32.
  - Run the README real-GL gates and `RunVulkanSmoke.ps1`.
  - Never commit executables, objects, captures, `.spv`, `imgui.ini`, `demo_cube.obj`, `docs/index.bleve/` or `.superpowers/`.
  - No model names in commits.

**구현에서 정한 것**

점광원 여섯 면과 태양의 그림자 패스는 카메라의 투영과 내부 해상도로 모서리 레벨과 높이맵 밉을 정한다. 광원 뷰는 컬링과 깊이 기록에 쓴다. 카메라 근평면 안쪽의 모서리는 카메라까지의 거리로 투영 크기를 추정하며, 양 끝이 카메라 뒤에 있으면 최대 8단계, 그 밖에는 최대 16단계로 제한한다.

변위 방향은 같은 위치의 법선을 평균해 정규화한다. 꼭짓점 높이는 해당 위치의 첫 UV에서 읽고, 공유 모서리 위에서는 그 모서리를 처음 사용한 삼각형의 UV 두 개를 한 쌍으로 보간한다. 면 내부와 셰이딩에는 원래 UV를 쓴다. RT용 메시를 구울 때도 같은 규칙을 쓴다. Vulkan G-buffer 위치의 알파는 배경 0, 일반 표면 1, 변위 표면 `1 + |Magnitude|`로 기록해 그림자 바이어스의 상한을 정한다.

## Review Focus

1. **Cracks:** shared edges between patches with different levels show no cracks (identical edge-level computation on both sides).
2. **Depth mismatch:** PrePass/BasePass depth mismatch on tessellated meshes would show holes or z-fighting under equal-depth testing.
3. **Translucent sorting:** translucent objects that overlap and intersect stay stable while the camera moves. Clear glass is unchanged.
4. **Click selection:** GPU picking returns the same actor as CPU picking at viewport edges, with an odd-size viewport, in the editor viewport versus the full window, and with the readback row order flipped.
5. **Culling the displaced shape:** displacement past the original bounds is never culled by distance, frustum or shadow culling.

## Model assignment

Per the user's 2026-12-12 ruling, Astra is preferred for GPU work.

| Task | Owner | Why |
|---|---|---|
| T1 Tessellation + displacement | Codex Astra | New pipeline stages, binding script, TES displacement. |
| T3 GPU click selection | Codex terra | Region readback plumbing and editor selection. |
| T4 Forward translucency | Codex Astra | New lighting pass with BxDF permutations. |
| T5 Culling | Codex terra | CPU culling rules and bounds. |
| T2 RT BVH replacement + baked displaced meshes | Codex Astra, with Claude Fable advice on the BVH design first | Earlier user distribution: BVH replacement goes to Astra plus Fable advice. |

The order follows the spec: T1 → T3 → T4 → T5 → T2.

## Review bundles

- A = T1
- B = T3 + T4 + T5
- C = T2

Formal review goes to Gemini Neon if its quota is back, otherwise Claude opus. The recheck is done by the reviewer plus terra.

---

### Task T1: Hardware tessellation + displacement

- [ ] RHI:
  - tesc/tese stages and the patch control point count in the pipeline description;
  - `PATCH_LIST` topology;
  - the `tessellationShader` device feature, with a diagnostic when it is missing (fall back to untessellated);
  - GL `GL_PATCHES` when GL ≥ 4.0, otherwise an untessellated fallback with one warning.
- [ ] Binding script: handle tesc/tese stages.
- [ ] Material:
  - a displacement texture slot (linear colour space, P2 texture plumbing);
  - Magnitude and Center;
  - a `bTessellation` flag;
  - serialization and Details.
- [ ] Draw command:
  - a tessellation flag;
  - tess pipeline variants for ShadowDepth (point cube faces and sun), DepthPrePass and BasePass, sharing one TCS/TES;
  - the same instancing path.
- [ ] Tests:
  - **Crack-free plane:** a plane with a checker height map has no background pixels leaking through at patch seams, with adjacent patches at different levels.
  - **No depth holes:** equal-depth produces no holes; compare a tessellation-on capture against a reference where depth-equal failures would show as background.
  - **Byte-identical when off:** tessellation-off materials are byte-identical.
  - **Mip choice:** the TES mip selection is checked against the screen size.
  - **Captures:** a displaced plane and sphere, RT off.

### Task T3: GPU click selection

- [ ] Add region readback (1×1 or a small rect) to the RHI and the Vulkan device, alongside the full `ReadbackTexture`.
- [ ] Read the Identity G-buffer pixel under the click. The render-thread callback hands the result to the game thread, which maps instance ID → actor and replaces `EditorEngine::PickActor`.
- [ ] An empty click clears the selection.
- [ ] Keep CPU picking for the forward graph, or wherever Identity is unavailable.
- [ ] Tests:
  - GPU and CPU picking agree on a grid of points: viewport corners, odd size, flipped rows.
  - Empty space clears the selection.
  - No full-texture readback per click.

### Task T4: Forward translucency

- [ ] Add a `RenderTranslucency` pass after reflections:
  - back-to-front sort reusing the existing sort;
  - FS shading with the active model (Phong or PBR permutation, lights, IBL/sky ambient);
  - alpha blend, depth test on, depth write off.
- [ ] Material opacity and blend mode drive classification. Clear glass stays on the G-buffer path.
- [ ] Update `docs/rendering/hardware-raster-ray-effects.md`, removing the "alpha blending out of scope" line.
- [ ] Tests:
  - Three overlapping translucent quads composite in distance order, checked against CPU alpha math.
  - Clear-glass references are unchanged.
  - Opaque-only scenes are byte-identical.

### Task T5: Culling

- [ ] Distance culling with `MaxDrawDistance` at `FRenderScene` extraction.
- [ ] Shadow culling per light: radius, per-cube-face frustum, sun ortho frustum, and the `bCastShadow` flag (serialized, Details).
- [ ] Displaced bounds expanded by Magnitude.
- [ ] Tests:
  - Counts of culled draws per pass.
  - A displaced spike outside the original bounds is not culled.
  - Shadows are unchanged for in-range casters.

### Task T2: RT BVH replacement + baked displaced meshes

- [ ] Before coding: get Claude Fable design advice on the BVH, either a proper BLAS/TLAS through `VK_KHR_acceleration_structure` or a software BVH with SAH and a refit/rebuild policy. Pick based on what the current `UVulkanRayTracingBackend` actually uses, what both GPUs support, and BLAS reuse by geometry identity/revision.
- [ ] Settle the spec's open decision on the bake level and memory cap, and record it in spec 12.
- [ ] Replace the makeshift build (`UVulkanRayTracingBackend.cpp` ~77–106).
- [ ] Baked displaced mesh:
  - built once per material or mesh change;
  - tessellated at the decided level and displaced with the shared formula and height sampling;
  - goes into the BVH in place of the base mesh.
- [ ] Tests:
  - BVH correctness against brute-force intersection on random rays.
  - Ray shadows and reflections follow the displaced shape, compared with the raster silhouette.
  - BLAS reuse counters across instance-only changes.
  - Build-time and memory numbers on both GPUs.
