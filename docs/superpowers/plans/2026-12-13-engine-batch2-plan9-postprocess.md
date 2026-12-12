# Plan 9 (GPU post-process chain) Implementation Plan

> **For agentic workers:** Execute task-by-task. Steps use checkbox (`- [ ]`) syntax. You never dispatch subagents or other workers.

**Goal:** Replace the single Present pass (exposure, ACES, sRGB) with an Unreal-style `AddPostProcessingPasses` chain: one full-screen kernel pass per effect, RDG textures from pass to pass, the last enabled pass writes the output target. Effects: settings with contrast, saturation and vignette, built-in filters, Bloom, AutoExposure, FXAA, and a post-process volume that blends settings.

**Architecture:** `AddPostProcessingPasses(graph, view, sceneColor, outputTarget)` replaces `AddPresentPass` in `FSceneRenderer.cpp`, in both deferred and forward graphs, with a PassSequence that hands the output target to the last enabled pass. Point operations go in the one Tonemap pass. Only neighbour-reading work gets its own pass: histogram, bloom chain, FXAA, neighbour filters, and the separable Gaussian H/V. Settings travel as values in the view package (`FPostProcessSettings` with `bOverride_*`).

**Tech Stack:** C++17 Win32 VS2022, Vulkan (default) + deprecated GL, GLSL `Shaders/Vulkan/PostProcess*.glsl`, GL strings beside `HybridPresentationShaders.h`. The RDG barrier path already exists.

**Spec:** `docs/superpowers/specs/engine-refactor/14-postprocess-chain.md` is binding. Details the spec leaves open follow the Unreal 5.9 source listed in its "언리얼 참고 위치" table: read-only, inside the UE5.sln checkout at `C:\Users\kk409\Documents\Unreal_SourceCode\UnrealEngine`, never build it. Volume rules come from `05-render-features.md`. Decision rows are in `00-index.md` (2026-12-12 "계획 9").

## Global Constraints

- **Default image:** with default settings, the chain registers only Tonemap, and the image equals the current Present output. GL must be byte-identical. Vulkan must match the existing comparison references (P0b, P3, P4 local references).
- **Disabled effects:** register no pass (graph dump proves it). No per-frame allocation beyond RDG transient textures. No CPU readback (AutoExposure stays on the GPU through an extracted 1×1 history texture).
- **Pass names:** `PostProcess.<Effect>[.<Step>]`, for example `PostProcess.Bloom.Down2`.
- **Defaults (spec table):** ExposureMethod Manual, ExposureBiasEV 0, AutoExposureMin/Max EV -4/16, SpeedUp/Down 3/1, BloomIntensity 0, BloomThreshold 1.0, BloomSize 1.0, Contrast 1, Saturation 1, VignetteIntensity 0, VignetteRadius 0.75, bFXAA false, Filters empty. `FRenderQuality::exposureEV` becomes the project default of ExposureBiasEV.
- **Filter blending:** `out = mix(in, filtered, Weight × volumeWeight)`. Point filters (Negative, Grayscale, Threshold, Posterize) are applied inside Tonemap. Neighbour filters (Box, Gaussian H+V, Median, Sharpen, Sobel, Emboss) get their own pass, with `1/textureSize` offsets and no `textureOffset` for a variable radius.
- **GL (deprecated):** AutoExposure is not registered and is treated as Manual, with one warning. Every other effect is a full-screen fragment pass on both backends.
- **Unchanged contracts:** the `uDepthView` diagnostic skips Tonemap as today. RT-off contract unchanged. Developer Settings stay editor-only. The editor grid keeps its current place in the graph (before post-processing), so default images do not move. Revisit after-tonemap editor primitives only on request.
- **Build:** new files go in all six project and filter files. Serial MSBuild with `$env:_CL_='/FS'`, `/m:1 /nr:false`, Debug Win32. Real-GL README gates plus `RunVulkanSmoke.ps1`.
- **Commits:** never commit executables, objects, captures, `.spv`, `imgui.ini`, `demo_cube.obj`, `docs/index.bleve/` or `.superpowers/`. No model names in commits.

## Review Focus

1. **Default-settings image:** must not move. HDR range, the sRGB encode happening exactly once, and the viewport versus backbuffer output target.
2. **Last-enabled-pass handoff:** turning FXAA or an AfterTonemap filter on or off moves the sRGB encode and the output target correctly. No double encode, no missing encode.
3. **Viewport size:** resize, minimize and odd viewport sizes with the bloom mip chain (1/2…1/16 down to 1 px) and the histogram dispatch size.
4. **AutoExposure history:** survives frames and resets on world change or resize without NaN. Speed limits are respected.
5. **Volume blending:** `bOverride_*` honours partial overrides. Priority and blend radius follow Unreal `DoPostProcessVolume`. Filter weights fade at volume edges.

## Model assignment

Assignments follow the user's 2026-12-12 ruling that Astra is the better-value worker. Shader and GPU work goes to Astra, plumbing to terra.

| Task | Owner | Why |
|---|---|---|
| P1+P2 | Codex terra | Graph plumbing, settings struct, CVar migration. The Tonemap shader moves as-is. |
| P3 | Codex Astra | Ten filter kernels across both backends, Tonemap point-filter path. |
| P4+P5 | Codex Astra | Bloom chain plus histogram compute and extracted history: GPU-heavy, both share the Gaussian. |
| P6 | Codex Astra | FXAA 3.11 port. |
| P7 | Codex terra | Volume actor and component, blend rules, editor, serialization. |

## Review bundles

A = P1+P2, B = P3, C = P4+P5+P6, D = P7. The formal review goes to Gemini Neon when its quota is back, otherwise Claude opus. The recheck uses the reviewer plus a model from a different provider (terra). Tasks run strictly one at a time, because they share files.

---

### Task P1+P2: Chain skeleton, settings, Tonemap point operations

- [ ] Add `AddPostProcessingPasses` with the PassSequence skeleton. Tonemap does today's Present work and writes the output target. Remove `AddPresentPass`. Wire the deferred graph (after RenderReflections and EditorGrid) and the forward graph (after BasePass).
- [ ] Add `FPostProcessSettings` with `bOverride_*` and the world default (05 stage 1, serialized in the world `[PostProcess]` section; format 3 stays, and missing keys use defaults). Move `exposureEV` into ExposureBiasEV. The Render Settings slider edits the world default.
- [ ] Add contrast, saturation and vignette to Tonemap. Before coding, read Unreal `PostProcessCombineLUTs`/`PostProcessTonemap` and decide between a LUT and direct computation. Record the decision and the reason in the spec.
- [ ] Tests: graph dump shows `PostProcess.Tonemap` only under defaults. Settings serialize round trip. Changing each value changes the image, and defaults leave it byte-identical.

### Task P3: Built-in filters

- [ ] `EPostProcessFilter`: four point filters in Tonemap (before or after ACES by Location), six neighbour filters as their own passes (the Gaussian as H and V passes shared with Bloom), chained in array order per Location, each with a Weight.
- [ ] Tests: a capture per filter. Disabled filters are absent from the graph dump. Kernel checks on a small synthetic image against CPU references (spec table formulas).

### Task P4+P5+P6: Bloom, AutoExposure, FXAA

- [ ] Bloom: threshold extraction, then downsample 1/2…1/16, separable Gaussian per level, and upsample-add following Unreal `PostProcessBloomSetup`/`WeightedSampleSum`. Tonemap adds it scaled by BloomIntensity. At intensity 0, no pass is registered.
- [ ] AutoExposure: 64-bin log-luminance histogram compute, then trimmed mean, then exponential approach with SpeedUp/SpeedDown into the extracted 1×1 history (`RegisterExternalTexture`/`QueueTextureExtraction`). Tonemap reads it. Vulkan only; GL is Manual with one warning.
- [ ] FXAA: 3.11 console quality following Unreal `PostProcessAA`/`Fxaa3_11.ush`.
- [ ] Tests:
  - Bloom spreads around a bright emitter.
  - The exposure convergence curve over N frames matches the speed.
  - FXAA reduces stair steps on a diagonal edge (edge-gradient metric).
  - Odd and tiny viewport sizes.

### Task P7: Post-process volume

- [ ] `APostProcessVolume` and `UPostProcessComponent` (05 stage 2). The game thread blends the settings by priority, blend radius and blend weight (Unreal `DoPostProcessVolume`, `OverridePostProcessSettings`). Filter presets go in the blendables array. Values travel in the view package. Editor: Add menu and Details.
- [ ] Tests:
  - Values change smoothly across the blend radius.
  - Overlapping volumes resolve by priority.
  - Partial overrides.
  - Serialization and undo/PIE clone.
