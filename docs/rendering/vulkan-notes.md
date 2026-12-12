# Vulkan Win32 validation and shader probe

## Validation layer

Run `powershell -NoProfile -ExecutionPolicy Bypass -File Scripts/BuildVulkanValidationLayers32.ps1` from the repository. The script builds the official [Vulkan-ValidationLayers SDK tag](https://github.com/KhronosGroup/Vulkan-ValidationLayers/tree/vulkan-sdk-1.4.363.0) for Win32 and installs the layer under `Tools/VulkanLayers32/bin`. It creates a temporary V: drive mapping to shorten Visual Studio paths; V: must be unused. Source and build files are under `Tools/v13-layer-build/`.

The layer's official `update_deps.py` builds the pinned Khronos dependencies. The script uses a filtered copy of the dependency manifest outside the source clone: 32-bit builds do not use mimalloc, and test-only dependencies are skipped. Release uses MSVC `/O2` with whole-program optimization disabled: the installed v143 14.38 toolset failed with C1001 during link-time code generation. No engine build depends on the Vulkan SDK.

For a validation run set `VK_ADD_LAYER_PATH` to the absolute `Tools/VulkanLayers32/bin` directory in that process. To explicitly enable the layer for the 32-bit SDK diagnostic:

```powershell
$env:VK_ADD_LAYER_PATH = (Resolve-Path Tools/VulkanLayers32/bin).Path
$env:VK_INSTANCE_LAYERS = 'VK_LAYER_KHRONOS_validation'
& 'C:/Windows/SysWOW64/vulkaninfo.exe' --summary
```

The local Win32 diagnostic and layer DLL both report PE machine `0x014c`. Loader tracing showed that the installed `VkLayer_khronos_validation.dll` was inserted; loader and implicit-layer warnings are separate from validation messages.

## GLSL auto-binding probe

SDK `glslc` 2026.4 compiled GLSL 450 vertex and fragment probes with `-fauto-bind-uniforms -fauto-map-locations`; neither shader declared binding numbers. The repository's SPIRV-Reflect reported:

```glsl
// Vertex
#version 450
layout(set=0) uniform Camera { mat4 mvp; } camera;
layout(set=0) uniform Light { vec4 tint; } lightData;
layout(location=0) in vec3 position;
layout(location=0) out vec2 uv;
void main() { gl_Position = camera.mvp * vec4(position + lightData.tint.xyz, 1.0); uv = position.xy; }
```

```glsl
// Fragment
#version 450
layout(set=1) uniform sampler2D albedo;
layout(set=1) uniform sampler2D normalMap;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
void main() { color = texture(albedo, uv) + texture(normalMap, uv); }
```

Each stage was compiled separately as `glslc -fauto-bind-uniforms -fauto-map-locations -o probe.<stage>.spv probe.<stage>`.

| Shader | Resource | Set | Binding |
| --- | --- | ---: | ---: |
| Vertex | camera | 0 | 0 |
| Vertex | lightData | 0 | 1 |
| Fragment | albedo | 1 | 0 |
| Fragment | normalMap | 1 | 1 |

The explicit set numbers were retained. These results describe the tested modules; independently compiled stages still need a shared binding contract when the same descriptor set is used across stages. Probe sources are under `Tools/v13-layer-probes/`; the saved output is `.superpowers/sdd/2026-12-07-engine-refactor-batch13-vulkan-v1/task2-shader-bindings.txt`.

The allowed [KhronosGroup shaderc fork](https://github.com/KhronosGroup/shaderc) has no `vulkan-sdk-1.4.363.0` tag: cloning that tag failed. A 32-bit shaderc static-library build at the requested tag was therefore not assessed under the KhronosGroup-only download constraint.

Vulkan capture uses [stb_image_write v1.19](https://github.com/nothings/stb/blob/6b5799bae8a1fe3792691ef4b72ae26434c3e799/stb_image_write.h), vendored in `include/stb_image_write.h` and byte-identical to upstream commit `6b5799bae8a1fe3792691ef4b72ae26434c3e799` (80,947 bytes).

Vulkan descriptor remapping assigns stage-specific sets: vertex 0, fragment 1, geometry 2, compute 3; bindings start at zero in SPIRV-Reflect enumeration order within each stage. Sources specify neither set nor binding. A resource used by two stages appears in both stage sets.

V2 cube comparison (320×240, NVIDIA RTX 5060 Ti and AMD Radeon, render thread On/Off): colour mean absolute RGBA difference was 0; linear-depth RGB mean was at most 0.02004/255 and alpha 0, with no pixel differing by more than 8/255. The gate permits mean absolute difference at most 0.05/255 per channel and at most 0.1% of pixels differing by more than 8/255; depth uses a 100-unit display range. The scene includes an asymmetric rotated, negative-scale one-sided cube and a separate two-sided cube.
# G-buffer comparison (V3)

After the combined Vulkan and OpenGL build, run `Test/RunRHIGBufferComparison.ps1`.
It captures scenes 1–3 with render threading off and on, selects NVIDIA and AMD
through `r.Vulkan.Device`, and compares the eight G-buffer attachments and
linearized depth against OpenGL. Integer ID differences are permitted only at
GL 3×3 ID boundaries, for at most 0.1% of all pixels; a changed interior pixel
is the negative control. A missing Vulkan device is reported as SKIP;
errors after device creation fail the run. Binary attachments and PNGs are
written under `task3-evidence` in the batch 15 SDD directory. The same gate is
included in `Test/RunVulkanSmoke.ps1`.

Game windows render the scene using the Engine-owned Vulkan device. Phong and
PBR share a deferred graph that accumulates indirect light, direct light and
optional ray reflections in SceneColorHDR before Present. Flat and Gouraud use forward
passes. Present performs sRGB encoding for the UNORM swapchain. Comparison
targets use RGBA8 UNORM.

# Final image and game-window checks (V4)

Run `Test/RunRHIFinalComparison.ps1` to capture the final LDR image for each
scene and render-thread mode. Diffuse, forward and depth fixtures compare GL
with NVIDIA and AMD Vulkan. Deferred Phong fixtures compare against Vulkan
references because their normalized specular highlights differ from GL. Outputs in
`.superpowers/sdd/2026-12-07-engine-refactor-batch16-vulkan-v4/final-comparison`
contains `final.bin`, `final.png` and a capture log. Missing requested GPUs are
reported as SKIP. The validation layer is required; the script tests layer and
interior-pixel negative controls. The mean error limit is 0.05/255 per RGB
channel, or 0.25/255 for diffuse HDR scene 7d. The filtered floating-point
environment map can differ by 1/255 per channel from hardware filtering and
rounding. At most 0.1% of pixels may exceed 8/255 in every scene. The interior
negative control also uses the 0.25/255 mean limit.

`Test/RunVulkanSmoke.ps1` also runs the final comparison and game smoke for
both devices and render-thread modes. The game smoke renders 120 frames, resizes,
minimizes and restores its window, checks zero validation messages and saves a
`--capture=<path>` PNG. The legacy `--vk-capture=<path>` spelling is an alias.
Run it from the repository root with the 32-bit validation
layer installed as described above.

## PBR shading and captures

ShadingModel 3 selects Cook-Torrance. The lighting shader uses bit 4 for
SHADING_PBR, so indirect, direct and indirect with GI use IDs 17, 18 and 25.
Shadow projection stays at ID 4. RayEffects IDs 0 and 1 load on first RT use.
A missing ray variant only affects its own shading mode. The backend reports
the mode and permutation in backendReason. Vulkan bakes an irradiance cubemap
and a roughness-indexed GGX cubemap when PBR first uses an HDRI or gradient.
The bake samples the HDRI mip chain at a LOD derived from each sample's
solid angle. An unchanged sky reuses its cubemaps across world changes.
The BRDF integration LUT survives sky changes. Raster shading and ray hits
use the same maps, and raster IBL is available with RT off.
Reflection Strength blends split-sum IBL specular with the traced mirror
reflection at a factor of `strength * (1 - roughness)^2`. Both terms include
micro occlusion. Ambient Strength multiplies both PBR IBL terms. Available
diffuse GI replaces diffuse irradiance. A failed ray frame keeps IBL and
raster shadows. A failed IBL bake uses the directional sky approximation
and publishes its reason in `iblFallbackReason`.

Run `Test/RunPBRComparison.ps1` to compare the gradient and HDRI Vulkan sphere
grids with `.superpowers/baseline-p3/grid/` on both GPUs and thread modes. The upper row
is dielectric and the lower row is metal. Roughness increases from 0.1 to 0.5
to 0.9. The gate checks exact RGBA bytes, including across thread modes on
each GPU. It also checks the GL fallback, same-frame ray and reconstruction
failure recovery, and reflection blending against a constant sky and an
emissive object at strengths 0, 0.25 and 1.
The PNGs and logs go to `.superpowers/sdd/batch2-plan11/`. To record just
this suite, use `Test/RunPBRComparison.ps1 -RecordVulkanReferences`.

## Directional lights

Add a Directional Light and rotate it to aim its local -Z axis. Translation
does not affect illumination. Color times Intensity is incident radiance
without distance falloff. Use the existing Exposure EV control. The deprecated
OpenGL path skips suns with a warning. With no authored point light, GL
and the legacy CPU paths keep their respective fallback point lights.

Vulkan packs point lights first, then directional lights, up to 16 total.
The first sun with Cast Shadows checked receives a single orthographic map.
The slice extends to the farthest visible receiver corner's distance from
the eye rounded up to a power of two, capped at the camera far plane.
A bounding sphere of that slice fixes the XY extent for a given slice and
frustum, independent of camera orientation. The center snaps to whole
texels. Crossing a distance band changes the resolution. Large slices
can produce coarser edges because there are no cascades. Depth includes
all bounded casters, even those outside the view. Empty meshes are skipped.

Deferred lighting projects each depth map into its own R8 mask before the
additive LightPass. Flat and Gouraud sample depth directly. A valid ray mask
replaces both projections. Ray visibility uses the weighted direct-light sum,
including the contribution from unshadowed suns. Secondary hits use the
same incident radiance as primary shading. GI and reflection hits trace
a shadow ray toward the selected sun when shadows are enabled, using the
same material transmittance rules as primary shadow rays.

The PBR comparison gate also runs the sun-phong and sun-pbr fixtures.
It compares hard shadows with ray reconstruction to five-tap raster PCF.
The mean RGB difference must stay at or below 2/255, with at most 3% of
pixels differing by over 8/255. At least 1,000 pixels must darken in both
paths. The gate checks the single warning for two suns and mixed-light
recovery in the frame where reconstruction fails. A separate red-light
probe measures GI and reflected light with and without sun occlusion.

## Local Vulkan reference captures

The final, ray and editor comparison scripts read device- and render-thread-specific
references from `.superpowers/baseline-p0b/`. Keep that ignored directory with
the checkout, or copy it from the reviewed baseline when setting up a new checkout.
Missing files fail the corresponding comparison. The editor UI and the diffuse ray
fixtures still use GL/Vulkan comparisons.

To re-record an intentional rendering change, run the applicable comparison
script with `-RecordVulkanReferences` from the repository root on the reviewed
build. For example, run `.\Test\RunRHIRayComparison.ps1 -RecordVulkanReferences`
after a ray-lighting change. To refresh every suite, run
`.\Test\RunVulkanSmoke.ps1 -RecordVulkanReferences`. Review the new captures, then
run the comparison again without the switch to compare fresh output against them.

# Backbuffer readback (V7)

`Engine::RequestScreenshot` queues a backbuffer readback on the render thread;
the completion callback writes an RGBA PNG with top-first rows. Both OpenGL and
Vulkan capture the image before presentation. Vulkan allocates staging only for
requested captures and completes callbacks after the submitted frame finishes.
`--capture=<path>` captures the last frame on either backend.

# Vulkan editor checks (V5)

The Vulkan editor renders its viewport through the shared scene renderer and
draws Dear ImGui into the swapchain as the final pass. Viewport images end in
ShaderRead; UI texture descriptors are retired after the referencing frame
serial has completed. The legacy GL renderer override is disabled on Vulkan.
The game UI described in 08 is not implemented.

Run `Test/RunRHIEditorComparison.ps1` for the fixed editor world, camera,
dock layout and selection on GL and on NVIDIA/AMD Vulkan, with rendering
thread On and Off. Each capture under
`.superpowers/sdd/2026-12-08-engine-refactor-batch17-vulkan-v5/editor-comparison`
contains `editor.png`, top-first RGBA `editor.bin`, the actual framebuffer
size and viewport rectangle in `viewport.txt`, and a capture log. The validation
layer is required. The Phong viewport uses a Vulkan reference. The UI compares
GL against Vulkan. For both regions, each RGB channel must have mean absolute
error at most 0.05/255 and at most 0.1% of pixels may exceed 8/255. Layer
absence and changed interior pixels are tested as negative controls.

Run `Test/RunRHIEditorResizeSmoke.ps1` to change the docked viewport ten times,
resize and minimize/restore the window, and verify zero validation messages
and matching registered/released descriptor counts on NVIDIA and AMD. The
output captures are under the adjacent `editor-resize-smoke` directory. Both
V5 checks are included in `Test/RunVulkanSmoke.ps1`.

# Vulkan ray effects (V6)

`UVulkanRayTracingBackend` runs the existing packed ray scene through a Vulkan
compute pipeline for shadows, reflections, GI and translucent contributions.
The Vulkan RHI selects this backend directly. Initialization failure disables ray
effects and records the reason. OpenGL continues to choose its ray path from driver capabilities.
RT off performs no ray backend initialization, allocation, upload, dispatch or
barrier work. The compute pipeline, its shader, and reconstruction shaders are
created on first use. Replaced Vulkan buffers are retired after the referencing
frame serial completes. Vulkan release counters count transfer into that deferred
release queue; reconstruction owns eight textures while framebuffer objects
belong to the device cache.

`Test/RunRHIRayComparison.ps1` captures the ray scene on GL and on NVIDIA and
AMD Vulkan with render threading On and Off, HDR enabled and disabled, and
deterministic and stochastic configurations. It requires the validation layer
and synchronization validation, tests missing layers and corrupted interior
pixels, and reports an unavailable requested GPU as SKIP. Deterministic captures
use hard shadows, one sample, no GI and one frame. The mean RGB error limit
is 0.05/255, with at most 0.1% of pixels above 8/255. On the AMD deterministic
diffuse fixture with the gradient sky, the script can retry at 0.06/255 only if
every RGB channel differs by at most 1/255. For a filtered HDR
environment, a failed mean test is retried at 0.25/255 under Ruling 9; the pixel
limit remains 0.1%. Stochastic captures use GI and soft shadows for four frames:
each RGB mean is at most 0.25/255 and at most 0.25% of pixels exceed 8/255.

`Test/RunVulkanSmoke.ps1` runs this comparison and the GPU-specific
`--vulkan-ray-counters` gate. The latter checks 120 RT-off frames, 100 shared
cubes with one BLAS upload and one dispatch per frame, and BLAS reupload after
a mesh revision, plus Vulkan Compatible selection with no dispatch. Both gates
enable synchronization validation via `VK_LAYER_VALIDATE_SYNC=1`. Captures and logs are
under `.superpowers/sdd/2026-12-08-engine-refactor-batch18-vulkan-v6/`.


# Vulkan default and diagnostic OpenGL (V8)

Vulkan is the default for editor and game. `--rhi=gl|vulkan` takes precedence over the editor's `[Rendering] RHI=` setting. OpenGL remains available for diagnostics and emits a deprecation warning when selected or used as the fallback for an unavailable Vulkan implementation. `--vulkan-force-unavailable` is a diagnostic option to exercise that fallback. Settings omit `RHI=` for the Vulkan default and continue to read existing `RHI=Vulkan` entries.


## Vulkan-only build (V8)

`/p:EngineWithGL=false` removes the diagnostic OpenGL backend and its libraries from Engine and Template Editor/Game. Test retains GL for comparison. Explicit OpenGL requests log that the backend is not built and continue with Vulkan; if Vulkan is unavailable, startup logs the cause and fails. GL ray and educational renderer sources are under `Engine/Render/OpenGL/`.

## Tangent-space normal-map convention

Normal maps use the OpenGL/glTF **+Y (green-up)** convention. Image rows are loaded top-first, so increasing texture V points down the image. The shader decodes RGB as `2 * RGB - 1` and reverses the green component before applying the mesh tangent basis; green therefore points toward the image top (decreasing V). Invert the green channel of DirectX-style (-Y) normal maps before importing them; there is no material switch for that conversion. OBJ uses its imported UVs to generate tangents. The Assimp/FBX importer applies its `flipUV` option (enabled by default) to UV coordinates and derives the basis for those resulting UVs; it does not invert the normal-map green channel.
