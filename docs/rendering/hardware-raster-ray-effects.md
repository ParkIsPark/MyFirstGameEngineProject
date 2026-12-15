# Hardware raster and secondary ray effects

This is the current rendering and submission map. Earlier design plans are historical records. The two normal product modes are **Raster** and **Raster + Ray Effects**. Both Editor and Game use hardware raster primary visibility; the latter adds selected secondary shadows, GI, reflection, and clear-glass transport. CPU software raster and whole-frame pure GPU ray tracing are deprecated, developer-only teaching routes. The normal frame never renders a CPU image to bridge into OpenGL.

## Exact frame graph and color contract

`internalSize = outputSize * SSAA`, where SSAA is 1 or 2. Every scene-space pass uses the internal size; only the last pass resolves to output size.

```text
UHardwareRasterizer::RenderDepthPrePass -> RenderBasePass
  -> UHardwareGBuffer (coverage/position, geometric normal + ambient.r,
     shading normal/model, albedo/shininess, specular/mirror,
     exact object/material identity, precomputed direct + ambient.g,
     emissive + ambient.b, depth)
FRayEffectsScheduler::Execute and URayEffectsReconstruction::Reconstruct (optional)
  -> one backend execution, followed by reconstruction of shadow visibility and GI
ShadowDepth and SunShadowDepth (when opaque or translucent lighting needs raster shadows)
RenderDiffuseIndirect
  -> emissive + reconstructed GI or environment ambient into SceneColorHDR
RenderLights
  -> ShadowProjection when the raster shadow is needed, then additive LightPass into SceneColorHDR
RenderReflections (when optical output is valid)
  -> apply optical weighting and radiance to SceneColorHDR while preserving emissive
RenderTranslucency (Vulkan, when alpha-blended sections are visible)
  -> depth-test and alpha-blend into SceneColorHDR
EditorGrid (when requested)
UHybridPresentationPass::Present
  -> linear SSAA resolve -> exposure -> ACES fitted -> linearToSRGB once
```

The point-light implementation is injected from `Shaders/SharedLightingShaderSource.h` into hardware Flat/Gouraud pre-lighting, raster Phong, GL3.3 fragment rays, and GL4.3 compute rays:

```text
d2 = max(dot(lightPosition - position, lightPosition - position), 0.01)
radiance = lightSource / d2
diffuse = albedo * radiance * max(dot(N,L), 0)
specular = specularColor * radiance * pow(max(dot(N,normalize(L+V)),0), max(shininess,1))
direct = diffuse + specular
summedDirect = sum(direct[i])
```

The additive LightPass writes masked direct light into SceneColorHDR. A valid
reconstructed RT mask multiplies the summed direct light per RGB channel. The
raster shadow projection applies its scalar visibility only to the designated
light. An unmasked light contributes its full direct light.

```text
I = reconstructedGI if available, otherwise environmentAmbient
D = masked direct light from LightPass
kt = rayTracedGlass ? 1 - clamp(opacity,0,1) : 0
kr = (1-kt) * clamp(LegacyMirror * ReflectionStrength,0,1)
a = 1-kt-kr
optical.rgb = kr*reflection + kt*(Fresnel*reflection + (1-Fresnel)*Beer*refraction)
HDR = emissive + a*(I + D) + optical.rgb
```

RenderDiffuseIndirect starts SceneColorHDR with emissive and `I`. GI replaces
environment ambient when available. When reconstruction fails, the same frame
uses environment ambient and raster shadows, and valid optical output still
contributes. RenderReflections blends `optical.rgb + (1-a)*emissive` over
SceneColorHDR with source One and destination SrcAlpha. This keeps emissive and
destination alpha intact. Missing optical output leaves the accumulated color
intact, and uncovered pixels retain the procedural or HDRI sky.

Presentation evaluates `exposed = HDR * exp2(ExposureEV)`, applies the ACES fitted curve, then performs the engine's only linear-to-sRGB conversion. Base-color textures are uploaded as sRGB and decoded once by sampling. HDR environments and numeric buffers remain linear; no material/ray shader applies manual gamma.

## Build, capabilities and routing

Use Windows, VS2022 with C++ workload/Windows SDK, C++17, and Win32. Dependency setup is vendored: headers in `include`, libraries in `lib`, runtime DLLs beside the executable in `bin`, and Lua 5.4.9 with the local `LUA_GCINSPECT` patch in `ThirdParty/Lua`. A clean Vulkan shader build also needs the Vulkan SDK `glslc` compiler on PATH and a suitable graphics driver.

`Engine::Init` tries OpenGL 4.3 compatibility and then 3.3 compatibility, initializes GLEW after making the context current, probes the actual version/entry points and establishes a context-generation identity. Below 3.3 is fatal. Hardware geometry, G-buffer, raster lighting, reflection, presentation, and the OpenGL 3.3 ray path use GLSL 330. The OpenGL 4.3 ray path uses GLSL 430, SSBOs and image outputs.

| Runtime route | Ray behavior |
|---|---|
| RT off | No ray backend initialization, allocation, upload, draw, dispatch, or synchronization. |
| Vulkan | Uses `UVulkanRayTracingBackend`. If initialization fails, raster rendering continues. |
| OpenGL | Uses the OpenGL 4.3 path when driver capabilities and the required entry points are present, with OpenGL 3.3 fragments otherwise. An initialization failure on the OpenGL 4.3 path tries OpenGL 3.3 once. |

A recoverable backend upload/draw failure clears that frame's secondary outputs, keeps raster output, records a reason and retries next frame. The scheduler deduplicates warnings. A backend being allocated is not proof it contributed to the current frame: inspect effective backend, reason and call/draw/dispatch deltas. `activeRayBackend=None` identifies a raster-only frame or a frame where ray effects failed.

## Editor and Game call stacks

Context and capability setup precede either route:

```text
Template/main.cpp or Test/main.cpp
  -> Engine::Init -> choose RHI and create the GLFW window
     -> OpenGL: compatibility context -> glewInit -> ProbeGraphicsCapabilities -> SelectRayBackend
  -> Engine::Start
     -> Vulkan: initialize the Vulkan device -> SelectRayBackend
```

The Editor route uses an offscreen texture destination:

```text
Engine::Run (Editor role) -> EditorEngine::OnStartup
  -> worldRenderer_.Init + local Developer Settings + editor world load/build
frame -> EditorEngine::Render -> FEditorViewportClient::Draw -> RenderViewport
  -> choose ActiveWorld and Editor/PIE quality -> update camera
  -> viewportTarget_.Resize -> RayTracingBackendSelection() (read the startup selection)
  -> Developer override controller (None -> normal callback)
  -> FSceneRenderer::Render
     -> ExtractRenderScene (one immutable snapshot)
     -> normalize hardware primary and suppress RT for Flat/Gouraud
     -> BuildRenderPipelinePlan
     -> FRenderTarget::Begin (save caller FBO/viewport)
     -> FHardwareWorldRenderExecutor::Execute
        -> FOpenGLCommandList (FOpenGLStateScope saves external GL state)
        -> UGPUMeshCache::BeginFrame -> PrepareEnvironment -> UHardwareGBuffer::Resize
        -> DepthPrePass: UHardwareRasterizer::RenderDepthPrePass
        -> HardwareGBuffer: RenderBasePass -> UGPUMeshCache::Acquire -> indexed draws -> ReleaseUnused
        -> close command list before the direct-GL ray backend
        -> optional RayEffects: FRayEffectsScheduler::Execute
           -> factory -> Vulkan or the capability-selected OpenGL ray backend
           -> URayEffectsReconstruction::Reconstruct
        -> ShadowDepth -> RenderDiffuseIndirect -> ShadowProjection -> LightPass
        -> optional RenderReflections -> optional RenderTranslucency -> optional EditorGrid
        -> close command list -> Present -> target
     -> FRenderTarget::End (restore caller FBO/viewport)
  -> uiFrame_.BeginFrame -> DrawUI -> DrawViewport
     -> ImGui::Image(viewportTarget_.ColorTexture())
```

`Engine/RHI` defines the device, resource, pipeline and command-list interfaces; `Engine/RHI/OpenGL` implements them for OpenGL. `FOpenGLStateScope` is the external GL state boundary for a command list. Lists are closed while the ray backend runs and before the legacy Present call, so those direct-GL paths do not inherit an open list's state.

`UMesh` owns its `FMeshRenderData`, including its RHI buffers. Destruction queues GPU resource release; the queue drains with the active context and abandons names from a different context generation. `UGPUMeshCache` provides lookup and statistics, not frame-age ownership: `ReleaseUnused` prunes expired owners and does not evict a live mesh merely because it was unused in a frame. `residentResources` counts live unique mesh entries currently known to the cache.

The Game route loads the saved world and uses the backbuffer:

```text
Template Game main or Editor executable --game <world>
  -> GameEngine::Init -> Engine::Run
     -> GameEngine::OnStartup (renderer + Game quality)
     -> Engine::BootWorld -> GameEngine::WorldSetting / project StartupWorld
        -> FWorldSerializer -> script subsystem -> UWorld::BeginPlay
frame -> world Tick -> GameEngine::Render -> FGameViewportClient::Draw
  -> camera/frustum + backbufferTarget_.Resize
  -> RayTracingBackendSelection() from the active RHI
  -> FSceneRenderer::Render -> same extraction/planner/cache/G-buffer/
     lighting stages, optional ray backend and presentation chain above
  -> default framebuffer -> swap
exit -> world EndPlay -> GameEngine::OnShutdown -> subsystem shutdown
```

`Play (Window)` saves the active scene to a temporary world and starts the current Editor executable with `--game`; it therefore works without building a separate Game artifact. Generated outputs now have independent names, `bin/<Project>-Editor.exe` and `bin/<Project>-Game.exe`. DLL lookup remains colocated and the entry point still resolves the project root. The Game entry dispatches only GameEngine and never loads local Developer Settings. The shared project still compiles Editor/developer source units; the optimized Game link removes their unused routes. The resulting Game binary is checked for absence of the Developer Settings route/path.

The explicit Developer override branch is:

```text
Editor DeveloperSettingsPanel -> FDeveloperSettings -> FDeveloperOverrideController
  -> None: invoke shared FSceneRenderer normal callback
  -> SoftwareRasterizer / PureGPURayTracer:
     CreateDeveloperWorldRenderRoute -> FDeprecatedWorldRenderExecutor
     -> legacy implementation; readiness check and isolated teardown
```

Deprecated CPU software raster, whole-frame `UMeshRayTracer`, and CPU-G-buffer `UHybridPass` are educational/regression implementations. The hybrid implementation has no third Developer override. Normal Editor/Game settings cannot select these old modes. Override failure disables the route with a diagnostic; the following valid frame returns to hardware rendering.

## Remaining direct GL

- Raster and lighting initialization and resize retain native framebuffer and texture creation, attachment and cleanup, including `GL_MAX_*` limit queries. The native framebuffer contract remains in use.
- Lighting still uploads and replaces HDRI textures directly. These lifecycle and upload operations are outside the per-frame RHI draw path.
- The mesh upload adapter obtains vertex and index buffers through `FRHIDevice`; it keeps a compatibility VAO for native-handle checks.
- Shared Present still uses direct GL for its program, vertex array, state and final draw. The deprecated `UHybridPass` also keeps its existing direct-GL path.
- RHI's OpenGL implementation necessarily issues GL calls. Moving framebuffer lifecycle to transient RHI resources is future work.

## Shading, extraction and reuse

Flat evaluates a face-oriented/precomputed lighting result; Gouraud interpolates vertex lighting; Phong uses interpolated normals for per-pixel lighting. G-buffer semantics retain position/coverage, geometric and shading normals/model, albedo/shininess, specular/mirror, object/material identity, precomputed lighting and emissive, plus depth. Materials resolve component overrides, shared assets and mesh material slots. Textures, wrap behavior and component UV tiling remain part of that path. Multiple point lights contribute subject to measured device limits; truncation warns. Environment/HDRI provides sky and ambient radiance. Valid ray GI replaces the ambient term, ray visibility masks direct lighting, and ray optics blend over the accumulated lighting.

`UMesh::AssetId` is an immutable cache key and `GeometryRevision` is an explicit invalidation signal. Generators/importers finalize geometry. Call `MarkGeometryDirty` or `FinalizeGeometry` after edits; changing transforms or materials does not imply changing vertices/indices. `Material::RuntimeRevision` is likewise runtime-only and monotonic. Engine loaders, imports, editor commits, and cache replacements call `MarkRuntimeDirty`; code that mutates the currently public `texData`, dimensions, channels, or texture metadata directly must call it after the mutation. Raster and ray steady-frame signatures use this revision plus identity, dimensions, channels, path, and file timestamp, and never scan texture payload bytes. No per-frame geometry hash or readback is used. Extraction borrows large texture and triangle-slot arrays for the duration of one render call while copying scalar/transform state.

The deterministic performance fixture creates exactly 1, 100 and 1000 Actors referencing **one** `GenerateCube` result. Its 24 vertices/36 indices produce one resident GPU mesh resource and one initial upload, then one instanced indexed BasePass draw and one depth-only batch for opaque geometry. `instancesDrawn` counts the submitted BasePass and forward translucency instances, while `hardwareDrawCalls` counts actual calls and `instanceBufferUploads` counts per-pass instance uploads separately from geometry uploads. Repeated/transform-only frames add no vertex/index uploads; one geometry revision adds one reupload. Add/Cube resolves the shared basic-shape asset, so compatible instances can reuse it. Independently generated meshes keep separate identities. Multi-material geometry uses one draw per compatible section and texture; translucent instances remain individually ordered back-to-front.

Ray scenes use 16-bin SAH trees in the existing packed buffers. A mesh-local BLAS is shared by asset and bake identity and rebuilt on geometry revision. Changed instance data or BLAS offsets trigger a full TLAS rebuild. Material-only and output-size updates leave geometry resident. A mesh with non-finite positions is skipped before displacement and reported once. A new geometry revision retries validation.

With Vulkan tessellation support, displaced slots use a CPU bake at one segment per height texel, rounded up and limited to levels 1 through 64. The per-BLAS and scene budgets are 262,144 and 524,288 triangles. Level 1 keeps the base count and is exempt. The first instances use the available budget in extraction order. Reducing a level emits a warning. The stress test also checks a 100 MiB limit for its packed BLAS buffers. Their size varies with the number of nodes. GL uses base triangles.

The key tracks geometry revision, tessellation, displacement texture identity and height content, magnitude, center, wrap, tiling, scale and shear. Rotation, translation and shading-only edits preserve the bake. After a material revision changes, the cache compares the sampled red channel with mip zero once. Preview history follows the component and its displacement materials across extraction order changes. A changed key uses a resident full bake if available, otherwise level 1 until the next stable frame. Snapshots without a stable owner or component use the full budget immediately. Upload revisions stay monotonic across cache clears.

The raster tessellator remains view dependent. On a displaced shadow caster, the camera ray locates the baked receiver facet. Shadow rays start just above that facet along its world geometric normal. The usual distance epsilon still controls near intersections, self rejection and alpha and glass advances. Hard relief shadows bypass spatial filtering to keep shadows off parallel raised terraces. The surfaces can still disagree at silhouettes, steep steps and during level-1 previews or budget fallback.

RT master off has no ray pass; turning it off after use stops work while previously created resources may stay cached. Geometry, material, HDRI, ray outputs and target attachments are released by their owning objects. Context changes invalidate generation-labelled GL names; renderers reject mismatched target generations.

GL3.3 stores exact object/material identity bits in instance texel 3 and reads them with `floatBitsToUint`; it therefore has no separate typed instance-identity TBO. GL4.3 still consumes `FPackedRayScene::instanceIdentityTexels` through its typed `uvec4` SSBO. This is intentional backend packing, not a logical-output difference. Both backends are required to match effect masks and float probes within `0.015 + 0.025 * max(abs(a), abs(b))` per channel.

## Temporal history, glass, quality, and fallback

Vulkan and GL 4.3 keep ray history during ordinary camera motion. RDG pins the previous depth, world-space shading normal and object/material identity until the next graph finishes. RayAccumulate projects the current G-buffer world position with the previous view-projection matrix. It fetches one previous texel only when the point is in front of the camera, inside the frustum, on the same object and material, within roughly 1% in depth and aligned to a normal dot product of at least 0.95. Rejection starts that pixel from its current sample. Spatial GI filtering still uses three À-Trous passes.

At a GI hit the shader computes direct light and emission. The same projection tests select the previous frame's filtered GI as the remaining indirect path. That sample already includes the hit surface's diffuse response. The shader removes the previous GI strength before applying the current display multiplier. Off-screen and rejected hits use the existing environment lighting and can continue tracing up to the explicit GIBounces budget. A hit on the back of a surface also uses environment lighting. Screen-space feedback cannot gather additional bounces from sources behind the camera. A camera-facing surface may therefore show little or no change. Non-finite samples are discarded before temporal or spatial filtering. Nearly white enclosures can converge slowly. Reused diffuse GI omits the PBR hit's environment specular term. Zero bounces retains environment visibility only. The 15-sampler GL 3.3 diagnostic path keeps its original explicit tracing and resets on view changes.

A world switch, resize, projection change, scene or quality change, backend failure or context change resets the running average to frame zero. Without an explicit cut event the renderer infers a cut from more than two world units of translation or over 45 degrees of turn or roll in one frame. Mirror and glass accumulation restarts with the first sample after any camera movement. A match on the primary surface cannot establish a match for the reflected or refracted image. TemporalFrames caps the averaging window. Run `Test/RunRayBVH.ps1` to compare matched 32-frame single and multi-bounce Cornell captures and exercise GI and shadow reprojection on both Vulkan devices and GL 4.3.

For forward alpha blending, select `Blend Mode = Translucent`, set `Opacity` below 1 and leave `Ray Traced Glass` off. At opacity 1 the section uses the ordinary opaque passes. Vulkan sorts the visible sections by decreasing squared distance from the eye to each instance origin, preserving submission order on ties. Each section draws separately with a strict Less depth test against the existing depth buffer and no depth writes. Diffuse and ambient contributions are scaled by opacity while specular highlights remain visible; the destination attenuation also includes Fresnel. The result is therefore not a conventional uniform-opacity blend. This happens after reflections and before the grid and post-processing. Sorting operates per instance, so intersecting geometry and triangles within one mesh can still show ordering artifacts.

The fragment shader evaluates Phong (also for Flat and Gouraud views) or the PBR permutation, including material maps, emissive, ambient sky or PBR IBL, and the packed point and directional lights. Shadowed lights use the existing first eligible point cube and first shadow-casting sun map even when opaque pixels use ray visibility. Tessellation and displacement use the same patch stages as BasePass. These surfaces receive shadows and cast none. They leave the G-buffer and picking IDs untouched. Secondary rays skip their material slots, including on mixed meshes, so reflections, GI and ray shadows ignore them. The deprecated GL renderer warns once and skips forward alpha blending.

For clear glass enable `Ray Traced Glass`. Legacy translucent files containing `refraction` without the new flag load with glass enabled. This preserves the depth-writing G-buffer path and its local fallback with RT disabled. Clear glass uses `Blend Mode = Translucent`, `Opacity`, `Refraction`, `Transmittance Color`, `Transmittance Distance`, and `Cast Ray Traced Shadows`. The absorption conversion is `sigmaA=-log(clamp(color,.0001,1))/max(distance,.0001)` and `Beer=exp(-sigmaA*travelledDistance)`. Transport supports one closed-volume entry, same-instance/material exit search, one continuation hit/environment miss, Schlick Fresnel, and Snell refraction. Exit-boundary total internal reflection continues inside that same volume for at most four surface encounters, accumulating Beer distance, rather than substituting the unrelated camera-side entry reflection. An open/malformed volume or exhausted bounded search falls back to reflection and emits the existing deduplicated diagnostic. Transmissive shadows apply Fresnel and Beer attenuation without bending the shadow ray. PBR glass also supports rough/frosted optics using GGX-sampled microfacet normals. Masked materials, order-independent transparency, nested dielectrics, recursive mirrors and caustics are out of scope.

`Legacy Mirror` is the transitional compatibility scalar `mirrorFactor`; a value of 1 replaces local light when ray reflections are available. Clear glass does not overload it. If the ray backend is unavailable or fails, mirror and glass weights fall back to local 1 / mirror 0 / transmission 0, and lighting uses environment ambient and raster shadows. A reconstruction failure uses the same ambient and shadow fallback while preserving valid ray optics. The raster surface remains visible.

Defaults and accepted ranges are:

| Setting | Default | Accepted |
|---|---:|---:|
| SSAA | 1 | 1 or 2 |
| ShadowSamples | 4 | 1..16 |
| ShadowSoftness | 0.05 | nonnegative |
| GISamples | 4 | 0..32 |
| GIBounces | 1 | 0..4 |
| GIStrength | 1.0 | artistic multiplier |
| ReflectionStrength | 1.0 | 0..1 |
| ExposureEV | 0.0 | -16..16 |
| TemporalFrames | 32 | 1..32 |
| Anisotropy | 8 | 1..16, capped by device |

## Telemetry and verification

Read `FSceneRenderer::Stats()` (or Editor/Game `RendererStats()`) in a debugger. These getters expose read-only snapshots; they do not change render decisions or perform GL reads. Keep a value copy before the next frame to compare deltas.

With `r.RenderThread=1`, `gameThreadMs`, `renderThreadMs`, and `overlapMs` describe the latest completed frame and `renderThreadFrames` counts completed render-thread frames. The game thread constructs the world snapshot and ImGui frame; the render thread owns the context and executes the copied draw data and swap. The default is On; `[Render] RenderThread=0` selects Off.

| Counter group | Meaning |
|---|---|
| `hardwareDrawCalls`, `geometryUploads`, `geometryReuploads` | Lifetime indexed geometry submissions, initial vertex/index uploads and revision reuploads. One upload represents the vertex/index pair. |
| `hardwareGBufferPasses`, `rasterLightingPasses`, `presentPasses` | Successful completed passes. |
| `rayFactoryCalls`, `rayBackendInitializations`, `rayBackendCalls` | Lifetime creation, initialization attempts and render attempts. |
| `rayDraws`, `rayDispatches`, `rayMemoryBarriers` | Fragment draws versus Compute dispatches and their visibility barriers; Compute does not also increment rayDraws. |
| `rayResourceAllocations`, `rayReleasedResources` | Actual nonzero GL object names created and deleted, including temporary shaders, failed Init, rolled-back candidates, replacements and shutdown. Not GPU bytes or calls returning no name. Context abandonment is not deletion. |
| `rayBufferUploadCalls`, `rayTextureUploadCalls` | Actual submitted `glBufferData` and `glTexImage2D/3D` calls, including calls whose transaction later fails. Texture storage allocation with null pixels is included. |
| `raySceneUploadAttempts`, `rayBLASUploadAttempts`, `rayInstanceUploadAttempts`, `rayMaterialUploadAttempts`, `rayOutputAllocationAttempts` | Started candidate transactions/categories, including failed/retried work. Validation may reject an attempt before any GL upload call; use the call counters for actual submitted GL operations. |
| `rayBLASBuilds`, `rayBLASRebuilds`, `rayBLASReuses`, `rayBLASReleases`, `rayTLASBuilds` | CPU acceleration work. Reuse counts each valid key once per prepare. |
| `rayDisplacementBakes`, `rayDisplacementBakePreviews`, `rayDisplacementBakeReductions` | Full bakes, separate previews and full bakes limited by budget. |
| `rayBLASUploadBytes`, `rayResidentBLASBytes`, `rayResidentBakedTriangles` | Submitted BLAS bytes, current committed packed size and current displaced geometry count. |
| `raySceneUploads`, `rayBLASUploads`, `rayInstanceUploads`, `rayMaterialUploads`, `rayOutputAllocations` | Successfully committed transactions only. They intentionally do not count rejected candidates and must not be used as actual-work counters. Output allocations count committed resize/reconfiguration transactions, not current textures. |
| `residentGeometryResources`, `liveGBuffer*`, `liveMaterialTextures`, `liveEnvironmentTextures`, `liveRayOutputTextures`, `liveRayBLAS` | Current live ownership; returns to zero at owner shutdown. Cumulative totals do not reset. |
| target `OwnedAttachmentCount()` | Caller-owned target objects: texture viewport owns FBO/color/depth (3); default framebuffer owns none (0). |
| `cpuFramebufferGenerations`, `cpuReadbacks`, `cpuFramebufferUploads` | Zero in every normal hardware frame. |
| `activeRayBackend`, `backendReason` | Effective backend and selected/fallback/disable/failure explanation. |

`--render-performance-selftest` uses real OpenGL and production FSceneRenderer, tests 1/100/1000 shared cubes, raster and both OpenGL ray paths, off-after-on, ineligible backend, three BeginPlay/EndPlay cycles for each backend, repeated 64x64 -> 96x64 -> 64x64 targets, shutdown and restart. It also runs bounded production Editor and Game hooks with RT off/on, isolating local settings in a temporary directory. After warm-up, 100 size-stable frames must add zero ray GL allocations, buffer/texture uploads, or reconstruction allocations. Stable live counts with all effects and a textured/HDRI scene are geometry 1, G-buffer textures 9 + FBO 1, material texture 1, HDRI 1, raster outputs 2 + FBO 1, hybrid HDR 1 + FBO 1, ray output textures 3, reconstruction textures 8 + FBO 1, BLAS 1, target attachments 3. These are structural ownership invariants, not a GPU byte-memory or timing benchmark.

From repository root after `Engine.sln Debug|Win32`:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneRunnerSelfTest.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File Test/ScriptPackagingTest.ps1
.\bin\Test.exe --meshrevisiontest
.\bin\Test.exe --fbxtest
.\bin\Test.exe --deprecated-raytracer-lifecycle-selftest
.\bin\Test.exe --hw-raster-selftest=hardware.ppm
.\bin\Test.exe --raster-lighting-selftest=lighting.ppm
.\bin\Test.exe --ray-effects-selftest=rays.ppm
.\bin\Test.exe --render-performance-selftest
.\bin\Test.exe --ray-compute-init-selftest
```

Standalone tests own their own main and are outside Test.vcxproj. The runner documents compiler/linker commands and bounds each run to 60 seconds. Its outer finally removes only its dedicated artifact directory on compile failure or exception; per-process finally terminates only its owned process when necessary, waits, drains stdout/stderr and disposes handles. Logs and original compiler/process status survive. All gcc, g++ and cmd/MSVC calls share stderr-safe invocation with immediate exit capture for Windows PowerShell 5.1. Run `powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneRunnerSelfTest.ps1` for actual C and C++ compiler failures in all three branches plus safe start/nonzero/timeout/post-start exception probes. No arbitrary command-injection parameter is provided. Integrated gates exit after their checks; never run the no-argument interactive editor as a regression gate. Ray/hardware/lighting switches require the documented `=output.ppm` argument. The PPM gates intentionally read test output; production frames do not. Delete generated verification images after inspection. Serial generated builds should alternate `/t:Build /p:Configuration=Editor`, Game, Editor, Game with `/p:Platform=Win32 /m:1 /nr:false` and `_CL_=/FS`; both EXEs must stay present with unchanged hashes on the final up-to-date builds.

The ray gate injects real initialization, output-allocation and scene-upload failures in both implementations. Actual-work totals rise before rollback; committed revision/upload counters and prior live outputs remain unchanged. Retry records a second attempt and commits once. With a valid owning context, created/deleted name totals balance after shutdown, including retired scheduler backends. `liveRayBLAS` describes successfully committed GPU scene residency, not a CPU-packed candidate waiting for upload.

For startup failures check the active RHI, the actual GL version when using OpenGL, the driver, and the DLLs beside the executable. The Editor reports the effective backend for the last completed frame. The viewport and status bar expose `backendReason` for initialization, fallback and effect-pass failures. A successful retry restores the effective backend label. World, project and quality-profile readers ignore the retired `RayTracingBackend` key without warnings. Saved settings omit it. For black output verify positive target size, current generation, camera orientation and the G-buffer gate, then run raster and ray gates separately. A missing HDRI or material texture reports its own upload diagnostic. Long Windows build paths can exceed MSVC limits. Generate verification projects under a short temporary parent.

Upload paths isolate the caller's unpack PBO and all baseline alignment/row/image/skip layout fields, restoring them on success and failure. Lighting uploads use a captured texture unit, never an uncaptured caller unit 10+. Render-target allocation and Begin/End preserve distinct read/draw framebuffer bindings. Compatible effect FBOs select `GL_NONE` for reading before completeness checks, including GI-only and reflection-only masks. The ray gate enforces the GL3.3 read-buffer rule on actual FBOs even when the driver implements a newer relaxed rule, and exercises hostile-state allocation, refresh, resize, rollback and exact uploaded texels. This is not a claim of testing on a physical 3.3-only driver.

## File-by-file engine and assignment map

Paths are relative to the repository root; paired headers define the contracts implemented by each source.

| Files | Responsibility |
|---|---|
| `Template/main.cpp`, `Test/main.cpp` | Entry role dispatch; bounded integration gates live in Test. |
| `Engine/Framework/Engine.cpp/.h` | Context, GLEW, capability selection, world/subsystem lifecycle. |
| `Engine/Render/FGraphicsCapabilities.cpp/.h`, `FGL43ComputeApi.cpp/.h` | Actual driver capabilities, backend policy and Compute entry-point validation. |
| `Engine/Editor/EditorEngine.cpp/.h` | AddActor, camera, clone/Play/Stop, viewport and shared renderer call. |
| `Engine/Framework/GameEngine.cpp/.h` | Saved-world runtime, quality, shared renderer/backbuffer call. |
| `Engine/Render/FSceneRenderer.cpp/.h` | One scene extraction, normal hardware executor, optional scheduler, aggregate telemetry. |
| `Engine/Render/RenderingThread.cpp/.h`, `Engine/Framework/FEngineLoop.cpp` | Render command queue, context handoff, per-frame timing, and ordered present. |
| `Engine/Editor/FUIApplication.cpp` | Game-thread ImGui construction and copied draw data for render-thread execution. |
| `Engine/Render/FRenderFeatures.h`, `FRenderQuality.h`, `FRenderPipelinePlan.cpp/.h` | Named feature/quality contract and ordered pass plan. |
| `Engine/Render/FRenderScene.cpp/.h`, `FRenderOutputs.h` | Immutable per-call scene and backend-neutral output semantics. |
| `Engine/Render/UGPUMeshCache.cpp/.h`, `FGPUMeshResource.h` | Identity/revision cache, upload adapter, ownership counters. |
| `Engine/Render/UHardwareRasterizer.cpp/.h`, `UHardwareGBuffer.cpp/.h` | Real VAO/VBO/EBO uploads, indexed instance/material draws, GPU attachments. |
| `Engine/Render/URasterLightingPass.cpp/.h`, `Shaders/HardwareRasterShaders.h`, `Shaders/RasterLightingShaders.h`, `Shaders/SharedLightingShaderSource.h` | Split ambient/direct raster lighting and the one shared point-light source. |
| `Engine/Render/URayEffectsReconstruction.cpp/.h`, `FRenderHistory.cpp/.h` | History signatures, temporal accumulation, bilateral/A-trous reconstruction, invalidation. |
| `Engine/Render/UHybridPresentationPass.cpp/.h`, `Shaders/HybridPresentationShaders.h`, `FRenderMath.cpp/.h` | Optical/local energy weights, linear HDR composition, SSAA resolve, exposure, ACES, sole display conversion. |
| `Engine/Render/IRayTracingBackend.cpp/.h` | Scheduler, fallback/failure latching, backend contract and cumulative totals. |
| `Engine/Render/UGL33RayTracingBackend.cpp/.h`, `Shaders/RayEffectsFragmentShaders.h` | Secondary fragment ray effects with buffer textures. |
| `Engine/Render/UGL43RayTracingBackend.cpp/.h`, `Shaders/RayEffectsComputeShaders.h` | Secondary compute effects, SSBO/images and memory barrier. |
| `Engine/RayTracing/FRaySceneCache.cpp/.h`, `Engine/Acceleration/BVH.cpp/.h` | Mesh BLAS, instances/TLAS/material revisions and acceleration layout. |
| `Engine/Render/FRenderTarget.cpp/.h` | Move-only target ownership, resize, binding restore and context validity. |
| `Engine/Mesh/UMesh.cpp/.h`, `UMeshComponent.cpp/.h`, `Material.cpp/.h`, `UMaterial.cpp/.h` | Cube generators/revisions, shared references, material/texture assets. |
| `Engine/World/UWorld.cpp/.h`, `AActor.cpp/.h`, `USceneComponent.cpp/.h` | Spawn/list/transform ownership, C++ Actor rotation/lifecycle and script dispatch. |
| `Engine/Serialization/FWorldSerializer.cpp/.h`, `Engine/Framework/FProjectDescriptor.cpp/.h` | Format 1/2 migration to named format 3; script/project defaults preservation. |
| `Engine/Developer/FDeveloperSettings.cpp/.h`, `FDeveloperWorldRenderRoute.cpp/.h`, `Engine/Editor/DeveloperSettingsPanel.cpp/.h`, `Engine/Core/FFeatureLifecycle.cpp/.h` | Local preferences, explicit overrides and lifecycle badges/warnings. |
| `Engine/Render/FDeprecatedWorldRenderExecutor.cpp/.h`, `URenderer.cpp/.h`, `UHybridPass.cpp/.h`, `Engine/RayTracing/UMeshRayTracer.cpp/.h`, `Engine/Rasterizer/URasterizer.cpp/.h` | Explicitly deprecated educational implementation and regression boundaries. |
| `Engine/Script/*`, `Engine/Editor/FEditorScriptWorkflow.cpp` | Project Lua integration; see the linked scripting guide for individual files. |
| `Scripts/GenerateProject.ps1`, `Template/Template.vcxproj`, `Template/Package.ps1` | Independent Editor/Game artifacts, linked/package paths, Lua packaging. |
| `Test/RenderPerformanceInvariantTest.cpp`, `RunStandaloneTests.ps1`, `RunStandaloneRunnerSelfTest.ps1`, `main.cpp`, `Fixtures/box.fbx` | Structural tests, standalone/failure-cleanup recipes, real-GL gates and deterministic import fixture. |

Assignment item 1, cube creation/draw: `EditorEngine::AddActor("Cube", name)` -> `UMesh::GenerateCube` -> `UMeshComponent`/`AActor` -> `UWorld::Spawn` -> `ExtractRenderScene` -> `FSceneRenderer::Render` -> `UHardwareRasterizer::RenderGeometry` -> `UGPUMeshCache::Acquire` -> `glDrawElementsInstanced`. Item 2, multiple cubes: Actor list -> one immutable extraction -> shared cache for shared asset identities -> one indexed draw per compatible section batch. Item 3, current click action: viewport selection reaches `EditorEngine::PickActor`; clicking Add/Cube uses `camera.eye + normalize(-camera.w) * 8`, then follows the draw path above. **Arbitrary viewport-surface click-position placement is not implemented by this migration.** Left-click ray selection and camera-forward Add are not a completed literal click-position rubric.

Rotation is authored in C++ `AActor::Tick`, reached through `UWorld::Tick`. The Actor-only Lua milestone exposes `Engine.Log` only. Its lifecycle pointer is `Engine::Run/BootWorld` (or Editor CopyWorld/OnPlay) -> `UWorld::BeginPlay/Tick/EndPlay` -> `AActor::Dispatch*` -> `UScriptComponent` -> isolated `FLuaScriptInstance` callbacks. World format 3 preserves script attachment configuration; VM/closures are runtime-only. See [Lua Actor scripting](../scripting/lua-actor-scripting.md).

This map describes project engine/integration responsibilities, not blanket authorship. Upstream `ThirdParty`, `include`, library/DLL binaries, Dear ImGui/ImGuizmo, GLEW/GLFW/GLM/Assimp, stb and Lua 5.4.9 retain their authorship/licenses. The project integrates these dependencies and supplies the described engine behavior; do not claim vendored code or hardware/driver work as original coursework. Lua provenance is in [ThirdParty/Lua/README](../../ThirdParty/Lua/README.md).
