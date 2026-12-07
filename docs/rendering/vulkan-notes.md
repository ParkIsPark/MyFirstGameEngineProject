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

V3 covers only deferred DepthPrePass and BasePass. Forward rendering and
shadows remain in V4.
