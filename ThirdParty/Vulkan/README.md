# Vulkan dependencies

Downloaded: 2026-12-06. Common tag: `vulkan-sdk-1.4.363.0`.

| Dependency | Official source | Commit | License |
| --- | --- | --- | --- |
| Vulkan-Headers | https://github.com/KhronosGroup/Vulkan-Headers | `6802bb4733b63ed5efd3adb308a6c885ef180ea1` | Apache-2.0 OR MIT (see individual headers) |
| volk | https://github.com/zeux/volk | `54fc0d7a72887cbfc5b030d26897b2b40ac53fb8` | MIT (see `../volk/LICENSE.md`) |
| SPIRV-Reflect | https://github.com/KhronosGroup/SPIRV-Reflect | `f3e261fda74ca81b44d1941931c6b7b5fe236d0e` | Apache-2.0 (see `../SPIRV-Reflect/LICENSE`) |

V0: compile volk as C, define `VK_NO_PROTOTYPES`, and register the necessary files in all six project files. Decide the shader compiler in V2.

Win32 validation layer: run `Scripts/BuildVulkanValidationLayers32.ps1` to build the official Vulkan-ValidationLayers `vulkan-sdk-1.4.363.0` tag into ignored `Tools/VulkanLayers32/bin`; see [Vulkan notes](../../docs/rendering/vulkan-notes.md) for use and shader-probe results.
