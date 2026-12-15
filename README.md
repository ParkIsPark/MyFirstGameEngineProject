# MyFirstGameEngine

A Vulkan engine and editor for Konkuk University Computer Graphics coursework. Editor and Game share one hardware renderer with two normal modes: **Raster** and **Raster + Ray Effects**. Phong and PBR use a GPU G-buffer; Flat and Gouraud use a forward branch. Optional secondary shadows, GI, reflection, and glass transport augment the deferred image. Ray effects are off by default. CPU software raster and whole-frame pure GPU ray tracing are deprecated, developer-only teaching routes.

The supported build is Windows, Visual Studio 2022, C++17, **Win32 (32-bit)**. Install the VS C++ workload, Windows SDK, and Vulkan SDK with `glslc` on PATH for a clean shader build. Dependency headers, libraries, runtime DLLs, and Lua 5.4.9 are vendored. Vulkan is the default RHI. OpenGL is deprecated and remains available for diagnostics via `--rhi=gl`; it requires **OpenGL 3.3 compatibility**, with **4.3 compatibility** preferred for Compute. Context creation tries 4.3 then 3.3; an actual context below 3.3 is a fatal startup error.

Select the backend with `--rhi=vulkan` or `--rhi=gl`. The editor also supports `[Rendering] RHI=OpenGL` in Developer Settings; command-line selection takes precedence. An unavailable Vulkan implementation falls back to OpenGL with a deprecation warning.

The default build includes the diagnostic OpenGL backend. Build Engine or Template with `/p:EngineWithGL=false` for Vulkan-only binaries; the Test project always keeps OpenGL for reference gates. In a Vulkan-only build, an OpenGL request warns and uses Vulkan, and an unavailable Vulkan implementation exits with its reason.

## Build and run

Open `Engine.sln`, select **Test**, **Debug | Win32**, and press F5. From a VS developer PowerShell:

```powershell
$env:_CL_='/FS'
msbuild Engine.sln /t:Build /p:Configuration=Debug /p:Platform=Win32 /m:1 /nr:false
.\bin\Test.exe
# Standalone runtime:
.\bin\Test.exe --game Content/EditorWorld.world
```

The editor provides an Outliner, Details, Content Browser and viewport. Click to select; hold RMB with WASD/QE to fly; scroll to move the camera; double-click an Outliner Actor to focus it. Move/Rotate/Scale gizmos edit transforms. Ctrl+S saves, Ctrl+Z/Y undo/redo, Ctrl+C/V copy/paste, and Delete removes the selection. Parenting preserves the world transform and rejects cycles or transforms that would require shear.

New World prompts for a name and a folder under Content. Ctrl+Shift+S opens Save World As; the first save of an untitled world also asks for a path. Existing files require overwrite confirmation. The editor asks whether to save unsaved changes before replacing a world or quitting.

Ctrl+O opens a searchable world picker. File → Recent Worlds lists recently opened or saved project worlds and removes missing entries.

In a generated project, File → New C++ Class creates an Actor or Component in Source, registers it with the game module, and opens the header in Visual Studio. Use Build → Build Game Module to load the new type.

In the Outliner or viewport, F focuses the selected Actor, W/E/R select move/rotate/scale, and Ctrl+D duplicates it. F2 renames the selected Outliner Actor or Content Browser entry. Editing shortcuts follow the focused panel.

Alt+P starts Play in Editor; Shift+F5 stops it; Escape stops it when the game viewport is not focused. Pause toggles pause, and F10 advances one frame while paused. The toolbar shows Playing or Paused and offers a Step button.

The Details component tree lists owned components. Select a component and use Remove Selected Component, or use its context menu. Required roots and lights stay attached; removal reattaches children when their transforms can be preserved.

Window → Output Log shows bounded Build, Lua and Editor messages with channel and severity filters, Copy and Clear. Select a Lua message containing a script path to open that script; recent editor errors also appear briefly over the viewport.

The viewport projection menu offers Perspective, Top, Front and Side views. In orthographic views, drag with RMB to pan and scroll to zoom; F frames the selection. Orthographic editing shows meshes regardless of their Max Draw Distance because its camera depth is fitted to the scene. View controls viewport overlays; Window reopens closed core panels. Help → Keyboard Shortcuts lists editor controls and links to scripting and game-module documentation.

The viewport Snap menu enables translation, rotation and scale snapping and selects their increments; these choices persist in local editor preferences. In the Content Browser, Duplicate (Ctrl+D) copies a single world, material or Lua asset beside the original and starts renaming the copy.

Reflected C++ properties declared with `PROP_DEFAULT(member, flags, value)` offer a Details reset button that restores the explicitly supplied default.

Moving or renaming Content entries shows known references before proceeding. The open world and project settings are updated; other world files are listed for manual review. Deletion also displays known references.

**Add / Cube** places a cube using the shared `/Engine/BasicShapes/Cube.mesh` asset eight units in front of the camera. It renders through the shared hardware path. Arbitrary viewport-surface click-to-place coordinates are **not implemented by this renderer migration**; viewport left-click currently selects an Actor. This distinction matters for a literal click-position assignment rubric. `AActor::Tick` is empty, so placed cubes do not rotate on their own; an attached Lua script can rotate them.

## Rendering

The toolbar offers Flat, Gouraud, Phong and PBR shading. Phong and PBR support ray effects. Vulkan PBR uses Cook-Torrance lighting for both raster and ray hits. OpenGL warns once and displays Phong when PBR is selected. Hardware raster primary visibility is mandatory. RT master off plans no ray pass and performs no ray factory, initialization, allocation, upload, draw, dispatch, or barrier work. RT master on adds only selected secondary effects.

Ray effects follow the active RHI. Vulkan uses its Vulkan ray-effects pipeline. The deprecated OpenGL diagnostic RHI uses its OpenGL 4.3 path when supported and otherwise uses its OpenGL 3.3 fragment path. A failure to initialize the OpenGL 4.3 path also falls back to the fragment path. If ray effects are unavailable, raster rendering continues. Existing worlds and project files can still be opened with their old backend key present.

Materials store base color, metallic, roughness, ambient occlusion, micro occlusion and emissive values, with base color textures and component UV tiling. Multiple inverse-square point lights and environment/HDRI contribute in linear HDR. PBR reflects the sky where traced reflections are unavailable. Clear glass instead uses Unreal-familiar `Blend Mode = Translucent`, `Opacity`, `Refraction`, `Transmittance Color`, `Transmittance Distance`, and `Cast Ray Traced Shadows`; it is closed-volume dielectric transport, not general alpha blending. The mesh cache is keyed by immutable asset identity and explicit geometry revision: compatible shared cube instances upload one geometry and use one instanced BasePass draw per section, plus a depth PrePass batch. Unchanged frames and transform edits never reupload its vertices or indices. Editing geometry requires `MarkGeometryDirty`/`FinalizeGeometry`.

Render Settings keeps separate Editor and Game quality profiles in `Config/EditorSettings.ini` and `Config/GameSettings.ini`. **Play** runs a cloned world in the editor; **Stop** ends it. In a generated project, **Play (Window)** builds and launches the separate Game executable with a temporary world.

Developer Settings is an Editor-only diagnostic panel. Its local, gitignored `Config/DeveloperSettings.ini` stores `[Rendering]` keys `LegacyOverride=None`, `ShowDeprecatedFeatures=true`, and `ShowExperimentalWarnings=true`. Deprecated/Experimental badges and warnings describe feature status. The two explicit legacy overrides are `SoftwareRasterizer` and `PureGPURayTracer`. Old CPU software raster, whole-frame GPU ray tracing, and the CPU-G-buffer `UHybridPass` are educational/regression implementations, not normal render choices. Developer Settings is excluded from project settings, worlds and packaged Game behavior.

See [the renderer guide](docs/rendering/hardware-raster-ray-effects.md) for resource counters, fallback troubleshooting, complete Editor/Game call stacks and the file-by-file assignment code map. Telemetry distinguishes actual GL allocation/upload work (including failed attempts and rollback) from successfully committed scene/output transactions and current live ownership.

## Projects, assets and Lua

Run `GenerateProject.bat`, or:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Scripts/GenerateProject.ps1 -Parent C:/Projects -Name MyGame
```

Generated projects use **Editor | Win32** and **Game | Win32**. Editor produces `bin/MyGame-Editor.exe`, `bin/Engine.dll`, and the game module `bin/MyGame.dll`; Game produces the independent monolithic `bin/MyGame-Game.exe`. Alternating incremental builds preserves both executables. `EngineRoot.props` initially links back to this repository. Set the startup world in File / Project Settings (`Setting/DefaultEngine.ini`).

## C++ game code and reload

Put game actors and components under the generated project's `Source/` directory. `Source/GameModule.cpp` implements `IGameModule` with `IMPLEMENT_GAME_MODULE` and registers the game types in `Startup` through `FModuleRegistrar`. The sample registers `ARotatingCube` and its class information. In a game DLL, use the registrar for actors, components, reflected classes, console sinks and Lua bindings; do not use the engine's static `REGISTER_*` macros.


The sample exposes fields to Details and world saves with reflection:

```cpp
REFLECT_BEGIN(ARotatingCube, AActor, "RotatingCube")
    PROP(Speed, PF_Editable | PF_Saved)
    PROP(Axis, PF_Editable | PF_Saved)
REFLECT_END()
```

Declare `StaticClassInfo()` in the class, register it in the module, and give each constructor-created component a stable, unique name with `CreateDefaultSubobject<T>("Name")`. Keep names stable across builds so saved component values can be matched after a reload. `Source/SampleRotator.h` and `.cpp` show the complete actor and its `Tick` implementation.

In the editor, **Play** builds the game project, reloads a changed game DLL, and starts Play-in-Editor. A build or reload failure stops Play and opens the Build Log with the failure reason. If rollback also fails, the status bar reports that the game module is inactive and asks for a rebuild; the same failed DLL contents are not retried. Building the Editor configuration in Visual Studio also triggers reload when the DLL changes; a change detected during PIE is applied after Stop. Engine DLL changes require an editor restart. The generated `Project.ini` stores the module name independently of the project folder; older generated projects create it from their manifest on first editor startup.

Build **Game | Win32**, then run the generated `Package.bat`. Packaging freezes the linked engine and dependencies into the project and creates a separate `GamePackage-<id>/` delivery containing the Game executable, runtime DLLs, content, shaders and Game settings. It excludes the Editor executable, Engine.dll, game DLL and HotReload copies. Safe `.lua` assets beneath `Content/Scripts` are preserved; local Developer Settings is excluded. See [game module debugger symbols](docs/scripting/game-module-debugging.md) for PDB handling.

Import OBJ/MTL, FBX (Assimp), or engine `.mesh` assets through the Content Browser, Details, or OS drag/drop. Content Browser Import copies assets into the current folder without placing an Actor; Lua scripts go under `Content/Scripts`. Viewport drops and Add to Scene place meshes. Imports copy assets and supported sidecars into `Content`. Shared `.material` assets can be assigned to multiple objects; saving an imported MTL creates a `.material` file. Point/Environment lights and Sphere/Box colliders are Actor components.

World saves now use **format 3** with named `[RenderFeatures]`. Legacy format 1 and 2 files migrate on load and re-save as format 3; old numeric renderer settings are migration input only. ScriptComponent order, enabled state and paths survive this migration.

Attach Lua through Details / Add Component / Script Component, then assign a `.lua` from `Content/Scripts`. Each attachment has its own environment; callbacks run only during Play. Scripts have `Engine.Log`, `Log`, `Vec3`, `Quat`, `Color`, `Time`, and a validated `self.Actor` handle with transforms and selected components. Scripts can use input, camera, deferred spawning, physics, audio, UI, events, level transitions, saves, Properties, sandboxed require, and PIE hot reload. See `Content/Scripts/Samples/Spinner.lua` for a complete example. See [Lua Actor scripting](docs/scripting/lua-actor-scripting.md), [Lua provenance](ThirdParty/Lua/README.md), and [sol2 provenance](ThirdParty/sol2/README.md).

## Game UI

Run a standalone game with `--game <world> --demo-hud` to show the demo HUD. In the editor, enable **Window → Demo HUD (PIE)** and start PIE. The demo includes an anchored health bar, button, slider, radial gauge and text input. Clicking the button changes health; dragging the slider changes the gauge.

Game C++ can access `GetWorld()->WidgetApp()` during `BeginPlay` and add a root with `FDemoHUD::Create()` or build its own widget tree. Remove its root during `EndPlay`. The template rotating cube does not create a HUD. Do not keep widget shared pointers in static storage across a game-DLL reload. UI headers are available through the engine include path as `../UI/<header>`. The text box supports UTF-8 insertion, cursor movement and deletion; key repeat is not yet supported. The widget editor and UI asset serialization remain future work; Lua can create runtime UI widgets.

## Verification and authorship

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneRunnerSelfTest.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File Test/ScriptPackagingTest.ps1
.\bin\Test.exe --meshrevisiontest
.\bin\Test.exe --deprecated-raytracer-lifecycle-selftest
.\bin\Test.exe --hw-raster-selftest=hardware.ppm
.\bin\Test.exe --raster-lighting-selftest=lighting.ppm
.\bin\Test.exe --ray-effects-selftest=rays.ppm
.\bin\Test.exe --render-performance-selftest
.\bin\Test.exe --ray-compute-init-selftest
powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunVulkanSmoke.ps1 -GLTessellationOnly
```

These bounded gates cover import/revision, migration, Lua, deprecated isolation, real hardware shading, secondary ray effects, 1/100/1000 shared cubes, and production Editor/Game routes. The PPM gates deliberately read test images; normal rendering does not. `--demo` and `--hw6` are interactive educational/regression viewers of earlier coursework.

Project-authored engine/integration work lives in the framework, world/components, rendering, import adapters, serialization, editor integration, scripting integration and tests. This is a code responsibility map, not a claim that every file or dependency was authored here. `ThirdParty`, `include`, libraries/DLLs, Dear ImGui/ImGuizmo, GLEW/GLFW/GLM/Assimp, stb and upstream Lua 5.4.9 retain their upstream authorship and licenses. See [CLAUDE.md](CLAUDE.md) for development conventions.

## World subsystems (C++)

Register a reflected world subsystem with `FModuleRegistrar::RegisterWorldSubsystem<T>`. The default world kinds are PIE and Game; override `ShouldCreateSubsystem` for editor worlds. Editor worlds do not tick these subsystems or call `OnWorldBeginPlay`; undo, redo, and load recreate them. Settings are edited under Project Settings → Subsystems and saved in `Config/GameSettings.ini`. This file is project data that should be committed in game projects; the engine repository ignores its own local copy.

## Script subsystems

Add Lua files beneath `Content/Scripts` in Project Settings → Script Subsystems. Entries execute in order in PIE and packaged games; the list is locked while playing. Each file returns its own table with optional `Initialize`, `OnStart`, `OnLevelLoaded`, `OnActorSpawned`, `OnActorDestroyed`, `Tick`, and `Deinitialize` methods. `Events.On`, `Events.Off`, and `Events.Emit` connect scripts within the same world; subscriptions end with their script. Each script has an isolated environment. An initialization failure disables that script, a tick failure suppresses later ticks, and initialized scripts are deinitialized once. See the generated project's `Content/Scripts/ScoreLog.lua`.
