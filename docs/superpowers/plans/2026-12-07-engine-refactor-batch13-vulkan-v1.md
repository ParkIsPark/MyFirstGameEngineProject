# Batch 13 — Vulkan V0 completion + V1 (device, swapchain, frame loop) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Choose GL or Vulkan at startup, and with Vulkan open a validated 1.3 device and swapchain on the existing window, clear and present every frame, survive resize/minimize/shutdown, and capture the presented image for evidence. GL stays the default and unchanged.

**Architecture:**
- `ERHIBackend { OpenGL, Vulkan }` is resolved once before `glfwCreateWindow` (command line `--rhi=gl|vulkan` > Developer Settings `[Rendering] RHI=` in the Editor > default OpenGL). Vulkan creates the window with `GLFW_NO_API` and skips GL context/GLEW.
- `Engine/RHI/Vulkan/` holds the backend. In V1 `FVulkanDevice` is its own class (it does not yet derive from `FRHIDevice`; that happens in V2/V3 when pipelines and resources exist). `FVulkanViewport` owns surface, swapchain and per-image semaphores; `FVulkanFrameSlots` owns the two frames-in-flight slots.
- In Vulkan mode V1 the engine frame is: game-thread work as today, then one render command that acquires, records a clear (dynamic rendering, synchronization2 barriers), submits and presents. No scene renderer, no ImGui (those are V2–V5); the Editor logs one clear warning that the UI is unavailable on Vulkan until V5.
- The render thread owns the device in On mode (spec 07 ③-4); with `r.RenderThread=0` the same calls run inline.

**Tech Stack:** Vulkan 1.3 through vendored volk + Vulkan-Headers (`VK_NO_PROTOTYPES`), GLFW `glfwCreateWindowSurface`, Win32 (32-bit). SDK 1.4.363.0 at `C:/VulkanSDK/1.4.363.0` for tools only (glslc, vulkaninfo); the engine build must not depend on the SDK.

**Spec:** `docs/superpowers/specs/engine-refactor/10-vulkan-migration.md` (V0, V1, verification), `07-rhi.md` ③ 1) 2) 4) 5) 8), decisions in `00-index.md` (2026-12-03 Vulkan ③, 2026-12-06/07 SDK and volk rows).

**Probes already done (2026-12-07, controller):**
- 32-bit loader works: `C:/Windows/SysWOW64/vulkan-1.dll` and `SysWOW64/vulkaninfo.exe` see NVIDIA GeForce RTX 5060 Ti (discrete, API 1.4.341) and AMD Radeon integrated (API 1.4.315). This is a hybrid-GPU machine.
- Implicit layers present: Overwolf overlay/OBS hook (duplicate-manifest loader warnings), AMD switchable graphics.
- Vendored GLFW header has `GLFW_NO_API`, `glfwVulkanSupported`, `glfwCreateWindowSurface`.
- V0 is not done: no backend switch, volk/SPIRV-Reflect are not compiled or registered.
- Direct `gl*` calls outside `Engine/RHI/OpenGL`: 1344 (largest: GL33/GL43 ray backends, imgui_impl_opengl3, UHybridPresentationPass, UHybridPass, UMeshRayTracer). This sizes V3–V6, not this batch.

**Out of scope:** shaders/PSO/clip correction (V2, batch 14), resources (V3), passes (V4), ImGui (V5), ray backend (V6), general readback API (V7), default switch (V8). Only a minimal swapchain capture is pulled forward for evidence.

## Global Constraints

- GL default path must be byte-for-byte unchanged in behaviour: existing real-GL gates, standalone 45/45 and ScriptPackagingTest 19/19 keep passing.
- Vulkan 1.3 instance; physical device must support 1.3 `dynamicRendering` and `synchronization2` and present to the surface; prefer discrete GPU; one graphics+present queue family.
- Frames in flight = 2: per slot one command pool + buffer, one fence, one image-acquired semaphore. Render-done semaphores are **per swapchain image**. A slot waits on its fence before resetting its pool.
- `vkDeviceWaitIdle` only at shutdown and swapchain recreation.
- Shutdown order: `FlushRenderingCommands` → render thread join → `WaitIdle` → swapchain/semaphores/fences/pools → surface → device → debug messenger → instance.
- Swapchain format: prefer `B8G8R8A8_SRGB` + `SRGB_NONLINEAR`, else the first supported; present mode FIFO. Minimized window (0×0 framebuffer) skips acquire/present until restored. `VK_ERROR_OUT_OF_DATE_KHR`/`SUBOPTIMAL` and framebuffer-size callbacks recreate the swapchain.
- Validation: in Debug builds enable `VK_LAYER_KHRONOS_validation` when the 32-bit layer is found (Task 2) plus a `VK_EXT_debug_utils` messenger. The gate counts only messenger WARNING/ERROR messages from validation; loader and implicit-layer chatter is not counted. If the layer is not found, log one line and continue (Release never loads it).
- Must work with `r.RenderThread=1` and `=0`.
- No committed binaries: validation-layer DLLs/JSON, `.spv`, captures and logs stay out of git (gitignore what is generated inside the repo).
- New sources go into all six project/filter files; volk.c and spirv_reflect.c compile as C (like Lua sources). `VK_NO_PROTOTYPES` and `VK_USE_PLATFORM_WIN32_KHR` are defined only where Vulkan headers are included through one engine header (`Engine/RHI/Vulkan/VulkanInclude.h`), not globally.
- Serial MSBuild with `_CL_=/FS`. Bus locks: `build:myfirstgameengineproject` (build/run), `file:myfirstgameengineproject-vcxproj` (project files).
- Workers do not commit.

## Rulings

1. **Backend selection precedence:** `--rhi=` on the command line > Editor Developer Settings `[Rendering] RHI=OpenGL|Vulkan` (local, never packaged, same rule as other developer settings) > OpenGL. Game builds read only the command line. Unknown values → OpenGL with one warning. Stats/diagnostics report the effective backend.
2. **V1 has no `FRHIDevice` subclass for Vulkan.** Making it derive now would mean stubbing GL-shaped methods (`ContextGeneration`, `DrainErrors`, `GeometryLimits`). Batch 14 reshapes `FRHIDevice` when the first Vulkan pipeline lands. Cost if wrong: one refactor of the class split in batch 14.
3. **Device override:** CVar `r.Vulkan.Device` (string, empty = auto). Auto = first discrete GPU meeting requirements, else first integrated. A value matches a device-name substring. Logged: chosen device, API version, driver, queue family, swapchain format/present mode.
4. **Evidence capture pulled forward:** swapchain images are created with `TRANSFER_SRC` usage when supported. `--vk-capture=<png>` (or the existing screenshot route if it maps cleanly) copies the last presented image through `vkCmdCopyImageToBuffer` into a host-visible buffer after that frame's fence and writes a top-row-first PNG with stb. This is test/evidence only; the general V7 readback API is not built here.
5. **32-bit validation layer:** built from the official `KhronosGroup/Vulkan-ValidationLayers` at tag `vulkan-sdk-1.4.363.0` for Win32 by a committed script, output outside git (`Tools/VulkanLayers32/`, gitignored). Engine finds it via `VK_ADD_LAYER_PATH` set by the gate script (not by the engine). If the Win32 build cannot be made to work, the worker stops and reports why; the controller then asks the user, because the V1 gate depends on it.

## Review Focus

1. Resize storms and minimize/restore while the render thread is On: the game thread must not touch swapchain state; recreation happens on the render thread with a flush first.
2. Hybrid GPU: the surface may be presentable only from one GPU's queue; selection must check present support per family, not assume.
3. Shutdown while a frame is in flight (both thread modes) must not destroy semaphores/fences in use and must not hang.
4. GL default path untouched: window hints, GLEW, ImGui init order identical when backend = OpenGL.
5. Implicit layers (Overwolf, AMD switchable) must not break instance creation or be counted as validation failures.

## Bundles and parallelism

| Bundle | Task | Worker | Files (owned) | Parallel |
|---|---|---|---|---|
| Q | 1 Backend switch + build integration | W-R | `Engine/Framework/Engine.*`, `Engine/Framework/FEngineLoop.*` (only if needed), `Engine/Developer/*Settings*`, `Engine/RHI/RHIDefinitions.h` (enum), `Engine/RHI/Vulkan/VulkanInclude.h`, six project files, `.gitignore`, `Test/main.cpp` (switch smoke) | with Task 2 |
| Q | 2 32-bit validation layer + shader probe | W-U | `Scripts/BuildVulkanValidationLayers32.ps1`, `ThirdParty/Vulkan/README.md` (append), `docs/rendering/vulkan-notes.md` (new), `Tools/` (gitignored output) | with Task 1 |
| R | 3 Vulkan device, swapchain, frame loop, capture | W-R | `Engine/RHI/Vulkan/*`, `Engine/Framework/Engine.*`, `Engine/Render/RenderingThread.*` (only the context hook), `Test/main.cpp` (`--vulkan-smoke`), six project files | after Q |

Review: bundle Q after Tasks 1–2, bundle R after Task 3 (formal Neon each, then recheck).

---

### Task 1: Backend switch and V0 build integration

**Files:** as in the table.

**Interfaces:**
- Produces: `enum class ERHIBackend { OpenGL, Vulkan };` in `RHIDefinitions.h`; `ERHIBackend ResolveRHIBackend(int argc, char** argv, bool bEditor, std::string& outReason)`; `ERHIBackend Engine::RHIBackend() const`.
- Produces: `Engine/RHI/Vulkan/VulkanInclude.h` (defines `VK_NO_PROTOTYPES`, `VK_USE_PLATFORM_WIN32_KHR`, includes `volk.h`); volk.c and spirv_reflect.c compiled as C in Engine.lib and Test.exe and the Template project.

- [ ] **Step 1:** Register volk.c, spirv_reflect.c and the new header in all six project/filter files (C compilation like Lua). Build passes with GL default.
- [ ] **Step 2:** Implement `ResolveRHIBackend` with Ruling 1 precedence; add `RHI=` to Developer Settings `[Rendering]` with safe default and diagnostics for invalid values.
- [ ] **Step 3:** In `Engine::Init`, branch before `glfwCreateWindow`: OpenGL keeps the current hint/context/GLEW path exactly; Vulkan sets `GLFW_CLIENT_API=GLFW_NO_API`, checks `glfwVulkanSupported()` and `volkInitialize()`; on failure logs the reason and falls back to OpenGL (window recreated with GL hints). In V1 Task 1 the Vulkan branch stops after window creation with "Vulkan backend not implemented yet" and exits cleanly; Task 3 fills it.
- [ ] **Step 4:** Test: `Test.exe --rhi=gl` and no flag run the existing GL gates unchanged; `--rhi=vulkan` reaches the stub and exits 0; `--rhi=bogus` → OpenGL + one warning. Standalone suite 45/45, ScriptPackagingTest 19/19.

### Task 2: 32-bit validation layer build and shader-binding probe

**Files:** as in the table.

- [ ] **Step 1:** `Scripts/BuildVulkanValidationLayers32.ps1`: clone/download official `KhronosGroup/Vulkan-ValidationLayers` tag `vulkan-sdk-1.4.363.0` into a fresh folder under `Tools/` (gitignored), fetch its declared dependencies with its own documented update-deps flow, configure with CMake `-A Win32`, build Release, and install `VkLayer_khronos_validation.dll` + `.json` into `Tools/VulkanLayers32/`. Print the folder to use as `VK_ADD_LAYER_PATH`.
- [ ] **Step 2:** Prove it loads in a 32-bit process: `C:/Windows/SysWOW64/vulkaninfo.exe` with `VK_ADD_LAYER_PATH` lists `VK_LAYER_KHRONOS_validation` (save output in the SDD folder).
- [ ] **Step 3:** Shader probe for batch 14 (report only, no engine code): with SDK `glslc` compile a small GLSL 450 VS/FS that declares `layout(set=0) uniform` / `layout(set=1) uniform sampler2D` without `binding`, using `-fauto-bind-uniforms` (and `-fauto-map-locations` if needed); read the result with SPIRV-Reflect (a throwaway tool in the scratch folder) and record whether explicit `set` is kept and what bindings were assigned. Also record whether a 32-bit shaderc static library is buildable from the official repo at the same SDK tag (try only if Step 1 succeeded; time-box it, report findings).
- [ ] **Step 4:** Write `docs/rendering/vulkan-notes.md` (how to build/use the 32-bit layer, probe results) and append the layer build line to `ThirdParty/Vulkan/README.md`.

### Task 3: Vulkan device, swapchain, frame loop and evidence capture

**Files:** as in the table.

**Interfaces:**
- Consumes: Task 1 `ERHIBackend`, `VulkanInclude.h`; Task 2 `Tools/VulkanLayers32/`.
- Produces: `class FVulkanDevice { bool Initialize(GLFWwindow*, bool bEnableValidation, std::string& err); void Shutdown(); bool BeginFrame(); void ClearAndPresent(const float rgba[4]); void RequestResize(int w, int h); void WaitIdle(); bool CaptureLastPresented(const std::string& pngPath, std::string& err); uint32_t ValidationMessageCount() const; }` (exact split into `FVulkanViewport`/`FVulkanFrameSlots` is the worker's choice).

- [ ] **Step 1:** Instance (1.3 API version, GLFW required extensions, debug utils + validation in Debug when found), debug messenger counting WARNING/ERROR validation messages, physical-device selection per Ruling 3 with per-family present check, logical device with dynamicRendering + synchronization2, one queue.
- [ ] **Step 2:** Swapchain per Global Constraints, per-image render-done semaphores, two frame slots; clear via `vkCmdBeginRendering` with `vkCmdPipelineBarrier2` transitions UNDEFINED→COLOR_ATTACHMENT→PRESENT_SRC.
- [ ] **Step 3:** Engine wiring: Vulkan branch of `Engine::Init` creates the device on the render thread (On) or inline (Off); the engine frame enqueues one clear+present command; framebuffer-size callback requests recreation (flush before recreate); minimize skips frames; shutdown follows the Global Constraints order. Editor prints the "UI unavailable on Vulkan until V5" warning once.
- [ ] **Step 4:** Capture per Ruling 4.
- [ ] **Step 5:** `Test.exe --vulkan-smoke` (runs with `VK_ADD_LAYER_PATH` from a gate script `Test/RunVulkanSmoke.ps1`): for render thread On and Off each — 120 frames of a known clear colour, programmatic resize to three sizes, iconify/restore, capture one PNG, shutdown. Pass = exit 0, validation messages 0, capture exists with the clear colour at the centre pixel (sRGB-encoded value checked numerically). Both device choices: auto (NVIDIA) and `r.Vulkan.Device=AMD`.
- [ ] **Step 6:** GL regression: standalone 45/45, ScriptPackagingTest 19/19, existing real-GL gates on default backend.
- [ ] **Step 7:** Evidence for the controller: the capture PNGs (On/Off, NVIDIA/AMD) and the smoke logs in the SDD folder. The controller views the PNGs before the bundle review.
