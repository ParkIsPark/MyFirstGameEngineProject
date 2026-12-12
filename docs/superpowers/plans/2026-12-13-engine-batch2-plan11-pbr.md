# Plan 11 (PBR materials) Implementation Plan

> **For agentic workers:** Execute task-by-task. Steps use checkbox (`- [ ]`) syntax. You never dispatch subagents or other workers.

**Goal:** Materials store one PBR set (BaseColor, Metallic, Roughness, AO, MicroOcclusion, Emissive + texture paths); Phong/Flat/Gouraud draw from converted values, a new PBR mode uses the lecture's Cook-Torrance, then texture maps with normal mapping, IBL and a directional light.

**Architecture:** One conversion (`ToPhong` in C++, `pbrToPhong` in GLSL), lecture BRDF terms in `Shaders/Vulkan/Include/BRDF.glsl`, model functions in `Include/ShadingModels.glsl`, selected by the `SHADING_PBR` permutation on the plan-10 lighting stages (RasterLighting stage permutations, ray hit shading). G-buffer keeps 8 targets with PBR values. GL (deprecated) freezes its formulas and only receives C++ converted values.

**Tech Stack:** C++17 Win32 VS2022, Vulkan (default) + deprecated GL, GLSL compiled by `Scripts/CompileVulkanShaders.ps1` (no set/binding), Assimp importer.

**Spec:** `docs/superpowers/specs/engine-refactor/16-pbr-materials.md` (binding; lecture formulas beat Unreal conventions). Decision rows in `00-index.md` (2026-12-08 and 2026-12-12 "계획 11"). P5 (atmosphere sky) is OUT: moved to the backlog by the user.

## Global Constraints

- Lecture formulas exactly (spec §1, §3.3, §3.4): D = GGX `r²/(π(NoH²(r²−1)+1)²)`, G = `min(1, 2·NoH·NoV/VoH, 2·NoH·NoL/VoH)`, F = Schlick `F0+(1−F0)(1−VoH)^5`, `F·D·G/(4·NoL·NoV)`, r = Roughness (no α = R²), roughness clamped ≥ 0.045 at shading; non-metal F0 = 0.04; no Specular property.
- Phong conversion: kd = BaseColor·(1−M), ks = F0 = lerp(0.04, BaseColor, M), shininess = clamp(2/r²−2, 1, 8192), ka = kd·AO, km = F0·(1−Roughness)², MicroOcclusion multiplies specular, Phong specular = `ks·(n+2)/8·(N·H)^n`.
- RT-off contract unchanged; RT off never touches the ray backend (no ray shader compile/load either).
- Flat, Gouraud, Phong keep distinct shading stages; PBR is a fourth deferred mode; forward graph never runs PBR.
- One geometry upload per shared mesh, instanced draws, immutable `AssetId`.
- New engine headers/sources registered in all six project/filter files.
- `textureLod` inside divergent ray loops.
- Serial MSBuild `$env:_CL_='/FS'`, `/m:1 /nr:false`, Debug Win32; shaders compile at runtime, so gates are required.
- Never commit executables, objects, captures, `.spv`, `imgui.ini`, `demo_cube.obj`, `docs/index.bleve/`, `.superpowers/`. No model names in commits.

## Review Focus

1. C++ `ToPhong` and GLSL `pbrToPhong` disagree (table: Roughness 0.045/0.3/0.5/1.0 × Metallic 0/1) — a test must pin it.
2. Old `.material`/world files with only kd/ks/shininess load through the inverse conversion once; saves always write new keys.
3. GL/Vulkan comparison gates: Phong highlights now differ by design (GL frozen). Gates must keep comparing GL vs Vulkan where formulas still match and gain new Vulkan reference captures for Phong/PBR; no gate may be silently disabled.
4. RT on in PBR mode: hit shading uses the same BRDF as raster (permutation), reflection weight `F_Schlick(N·V,F0)·(1−R)²`.
5. Ray failure / GI fallback from plan 10 still works in PBR mode.

---

### Task P0a: Material data, conversion, serialization, importers, editor

**Owner:** Codex terra — data plumbing with clear rules.
**Files (expected):** `Engine/Mesh/Material.h/.cpp`, new `Engine/Mesh/MaterialShading.h(.cpp)`, importers `UObjImporter.cpp`, `UFbxImporter.cpp`, editor Details (`Engine/Editor/...` material section, toolbar unchanged here), `EditorEngine.cpp` example materials, CPU educational renderers + GL paths + instance/ray packing call sites switched to `ToPhong`, repo `.material`/world fixtures re-saved, tests.
- [ ] Replace `ka/kd/ks/shininess/km` fields with spec §3.1 fields; `ToPhong(const Material&)` per Global Constraints; inverse conversion per spec §3.8 used by legacy-key reading and MTL/FBX import (Assimp PBR keys first).
- [ ] All existing consumers (GPU instance packing, ray scene packing, GL, CPU renderers) take `ToPhong` values so rendering keeps working before P0b; Details shows the new fields, legacy sliders removed.
- [ ] Tests: conversion table, inverse conversion, legacy-key load + new-key save round trip.
- [ ] Build, standalone, packaging, RunVulkanSmoke. Expected: images change only where materials changed numerically (report which scenes and why).

### Task P0b: Shader layers, G-buffer and instance layout, normalized Phong

**Owner:** Codex Sol — GPU layout and shaders.
- [ ] `Include/BRDF.glsl`, `Include/ShadingModels.glsl` with `pbrToPhong`, `PhongBxDF`, `D_Blinn` normalized specular; `-I` + `GL_GOOGLE_include_directive` in the compile script; the six copied Blinn-Phong lines (spec §2) collapse into the include for Vulkan shaders (GL frozen).
- [ ] G-buffer per spec §3.6, instance attributes per §3.7, ray scene packing in PBR values, remove the per-pixel model channel/branches (§3.5 last bullets). BasePass writes PBR values; conversion happens in lighting.
- [ ] Test pinning C++ `ToPhong` == GLSL `pbrToPhong` (Review Focus 1).
- [ ] Gates: update GL/Vulkan comparisons per Review Focus 3, re-capture new Vulkan references, show before/after Phong captures.

### Task P1: PBR mode (Cook-Torrance)

**Owner:** Codex Astra (usage comparison with Sol continues) — shader + permutation work.
- [ ] `ERenderShadingModel::Pbr`, toolbar PBR enabled, deferred condition widened (spec §3.5), `SHADING_PBR` permutation on lighting stages and ray hit shading, Cook-Torrance per Global Constraints, PBR env approximation before IBL (§3.5), RT reflection weight (§3.7), GL shows Phong with a warning.
- [ ] Sphere grid capture (metal/non-metal × roughness 0.1/0.5/0.9), RT on/off.

### Task P2: Texture maps and normal map

**Owner:** Codex terra (data/import) — tangent vertex attribute, `.mesh` v3, ORM/Emissive/Normal textures, ray hit normal map with `textureLod` (spec §4.1).

### Task P3: IBL

**Owner:** Codex Sol — compute prefilter (irradiance, GGX specular mips, BRDF LUT) at HDRI load; PBR ambient `irradiance·diffuse·AO + prefiltered·(F0·A+B)`; GI/reflection rules (spec §4.2).

### Task P4: Directional light

**Owner:** Codex Astra — `UDirectionalLightComponent` ("DirectionalLight" serialized), raster + ray, one orthographic shadow map through the plan-10 ShadowMask path (spec §4.3). Coordinate with plan 7 culling later (no CSM).

## Review bundles

- A = P0a + P0b (data and layout; Phong image changes), B = P1, C = P2 + P3, D = P4.
- Formal review: Gemini Neon when quota is back, else Claude opus; recheck: the reviewer + a different provider (Sol or terra).

## Resources

- `build:MyFirstGameEngineProject` lock for every build/gate (workers acquire it). Tasks run strictly one at a time (shared files).
- No local LLMs.
