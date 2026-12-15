# Lua Actor Scripting

## Scope and ownership

The engine embeds the official Lua 5.4.9 sources under `ThirdParty/Lua/5.4.9`. Those sources are upstream Lua with the narrow inspection-GC patch described in the provenance file, not project-authored code; provenance, SHA-256, license, and local build notes live in `ThirdParty/Lua/README.md`. The authored integration is the code under `Engine/Script` plus its Actor/World lifecycle, serializer, editor, generator, packaging, and tests.

There is exactly one engine-owned `lua_State` VM. `Engine` registers one `UScriptSubsystem` with `USubsystemManager`; `InitAll()` creates the VM before any gameplay `BeginPlay`, and `ShutdownAll()` closes it after every world and component has received `EndPlay`. A private Lua thread shares that VM and is used only as scratch stack for allocation-independent registry cleanup; it is not a second VM and is never exposed to scripts.

`FLuaScriptCache` reads a validated source file, compiles it with Lua, and stores bytecode plus a content hash in a shared `FLuaScriptAsset`. Every enabled, assigned `UScriptComponent` creates its own `FLuaScriptInstance`. The instance loads the cached bytecode into a separate environment, clones mutable safe-library tables, and owns independent registry references for its environment and callbacks. Two attachments can therefore share a compiled asset without sharing globals, closures, counters, or mutable library state.

## Script contract

All callbacks are optional. Define only those the attachment needs:

```lua
function BeginPlay()
    Engine.Log("started")
end

function Tick(deltaSeconds)
    Engine.Log("tick")
end

function EndPlay()
    Engine.Log("stopped")
end
```

`BeginPlay()` runs once after the runtime world starts. `Tick(deltaSeconds)` runs once per playing world frame and receives a Lua number in seconds. `EndPlay()` runs once only for an instance whose `BeginPlay()` completed successfully. A script with none of these functions is valid.

Core bindings use sol2 v3.3.0 on the existing VM:

```lua
Engine.Log(message) -- message must be a string
Log.Info(message); Log.Warn(message); Log.Error(message)
local v = Vec3(1, 2, 3) -- x/y/z, vector arithmetic, Dot, Cross, Length, Normalize
local q = Quat.FromEuler(Vec3(0, 0, 90)) -- degrees; q:Rotate(v), q * q
local c = Color(1, 0, 0, 1) -- r/g/b/a
local delta, elapsed = Time.Delta, Time.Now -- read-only game seconds
```

Future C++ modules register APIs through `FLuaBindingRegistry`; they must not bypass the subsystem's registry/lifetime boundary.

Actor scripts can also return a table whose methods receive `self`. `self.Actor` is a validated handle: `Name`, `IsValid()`, `Transform.Location/Rotation/Scale`, `GetComponent("Mesh" or "PointLight")`, and reflected `Get(name)` / `Set(name, value)` are available. Writing a reflected property requires `PF_Script`. Location is in world space; Rotation and Scale use the root component's relative values. Mesh components expose `Visible`; PointLight components expose scalar `Intensity`, `Color`, and `AttenuationRadius`. Handles become invalid at actor destruction or Play stop; access to an invalid actor raises `destroyed actor`. Existing global callbacks can access the same handle as `self.Actor`.

The available standard libraries are exactly base, coroutine, table, string, math, and UTF-8. Scripts do not receive `io`, `os`, `package`, `debug`, `dofile`, `loadfile`, or per-instance `load`.

## World callbacks and events

Configured world scripts return a table with optional `Initialize(self)`, `OnStart(self)`, `OnLevelLoaded(self)`, `OnActorSpawned(self, actor)`, `OnActorDestroyed(self, actor)`, `Tick(self, dt)`, and `Deinitialize(self)` methods. `OnStart` runs when Play begins; loaded actors then receive BeginPlay and OnActorSpawned before `OnLevelLoaded`. Destroy callbacks run after an actor's EndPlay while its handle is still valid. `Game.LoadLevel` starts a new world at the next frame boundary and invokes its callbacks again.

Every script has an `Events` table. `Events.On(name, fn)` returns a token; `Events.Off(token)` removes its subscription; `Events.Emit(name, ...)` passes all additional arguments to listeners in registration order. Listeners are scoped to the world, newly registered listeners begin with the next emission, and removed listeners are skipped. When a script ends or fails to initialize, its listeners are removed. A listener error is reported with the owning script and traceback; remaining listeners still run. Events can also be emitted from Lua coroutines. Listeners execute synchronously and cannot yield.

```lua
-- Actor script
function BeginPlay() Events.Emit("score", 5) end

-- World script
return {
    Initialize = function(self)
        self.token = Events.On("score", function(points) Engine.Log("score " .. points) end)
    end,
    Deinitialize = function(self) Events.Off(self.token) end
}
```

## Execution modes and lifecycle

Lua executes in Editor Play-in-Editor and standalone Game only. Assigning, saving, or ticking the editor world never runs gameplay callbacks. Details inspection executes the script top level and required modules with a sticky instruction limit and a 16 MiB Lua allocation budget and a 4 MiB source/bytecode limit. Only restricted safe libraries and core types are available; World, UI, Save, Audio, Events, Camera, Engine, Log, Wait, Timer, pcall, xpcall, coroutine, setmetatable, and pattern matching functions are unavailable during inspection. Automatic GC is suspended during inspection and a non-finalizing collection runs before the previous GC state is restored, because Lua normally disables hooks inside finalizers. In PIE, source and required-module changes are detected during play. Changed scripts restart their callbacks and keep their configured Properties; their other Lua state, widgets, event handlers, and pending coroutines are replaced. A syntax or top-level error leaves the old running instance in place. A failed BeginPlay stops that instance; editing the script again retries it during PIE. Game builds do not poll for hot reload.

Editor PIE call stack:

```text
Engine::Engine
  -> register UScriptSubsystem
Engine::Run / Engine::BootWorld
  -> USubsystemManager::InitAll
    -> UScriptSubsystem::Init (create VM, safe globals, cache)
EditorEngine::OnPlay
  -> CopyWorld(editorWorld) (configuration-only ScriptComponent copies)
  -> pieWorld->SetScriptSubsystem
  -> UWorld::BeginPlay
    -> AActor::DispatchBeginPlay
      -> UScriptComponent::BeginPlay
        -> UScriptSubsystem::CreateScriptInstance
          -> FLuaScriptCache::Load
          -> FLuaScriptInstance::Initialize
        -> FLuaScriptInstance::BeginPlay
          -> Lua BeginPlay()
Editor frame -> UWorld::Tick -> AActor::DispatchTick
  -> UScriptComponent::Tick -> FLuaScriptInstance::Tick -> Lua Tick(dt)
```

Standalone Game call stack:

```text
Engine::Run
  -> GameEngine::OnStartup
  -> Engine::BootWorld(projectRoot)
    -> GameEngine::WorldSetting / FWorldSerializer::LoadFromFile
    -> UScriptSubsystem::SetProjectRoot
    -> USubsystemManager::InitAll
    -> UWorld::SetScriptSubsystem
    -> UWorld::BeginPlay -> AActor -> UScriptComponent -> FLuaScriptInstance
main loop
  -> Engine::Tick -> UWorld::Tick -> ... -> Lua Tick(dt)
```

Cleanup differs between an Editor PIE Stop and standalone process shutdown.

An Editor PIE Stop destroys only the runtime clone and leaves the subsystem VM alive for a later Play session:

```text
EditorEngine::OnStop
  -> pieWorld_->EndPlay
    -> AActor::DispatchEndPlay (component insertion order, then Actor)
      -> UScriptComponent::EndPlay
        -> FLuaScriptInstance::EndPlay -> protected Lua EndPlay()
        -> unref callback functions and instance environment
  -> delete pieWorld_ -> destroy its C++ Actors and ScriptComponents
  -> VM remains initialized for the next Editor Play
```

When the editor application exits, `Engine::Run` calls `EditorEngine::OnShutdown`, which performs that same `OnStop`, before subsystem shutdown. Standalone shutdown intentionally retains the C++ world object until after the VM has closed:

```text
Engine::Run exit (standalone Game)
  -> world_->EndPlay
    -> AActor::DispatchEndPlay (component insertion order, then Actor)
      -> UScriptComponent::EndPlay
        -> FLuaScriptInstance::EndPlay -> protected Lua EndPlay()
        -> unref callback functions and instance environment
  -> Engine::OnShutdown
  -> USubsystemManager::ShutdownAll
    -> UScriptSubsystem::Shutdown
      -> invalidate any outstanding instance handles and registry references
      -> clear compiled cache
      -> lua_close
  -> delete world_ -> destroy the C++ world, Actors, and ScriptComponents
```

All script callbacks and normal instance releases therefore finish before subsystem shutdown. Standalone's later C++ object destruction cannot call Lua: `UScriptComponent::EndPlay` already cleared its lifecycle state, and subsystem shutdown invalidated any outstanding handles before `lua_close`.

The editor world is never the PIE world. `CopyWorld` clones serialized configuration into a runtime world; Stop destroys that clone and reveals the untouched edit world. A second Play creates fresh Lua instance state.

## Paths, serialization, and packaging

Authored paths use forward slashes and are project-relative:

```text
Content/Scripts/ExampleActor.lua
```

The path must name a file strictly beneath `Content/Scripts`. Absolute/rooted/drive paths, `..`, control characters, directory-only paths, alternate-data-stream spellings, and paths that physically escape through a symlink, junction, or other reparse point are rejected. Source is opened and validated by its physical file identity before it is read. Backslashes accepted at assignment are normalized before storage and diagnostics.

World format 3 serializes stable configuration only (legacy format 2 loads remain supported):

```text
  [Component]
Type = ScriptComponent
Enabled = 1
Script = Content/Scripts/ExampleActor.lua
```

An unassigned Script Component is valid and omits the `Script` field. The VM, Lua stack, compiled bytecode, closures, environment, registry references, callback state, and mutable script variables are deliberately never serialized. Multiple Script Components remain in Actor component order through save/reload.

The Content Browser categorizes safe `.lua` files beneath `Content/Scripts` as Script assets. Assigning an external `.lua` copies it into that directory after validation. Generated projects receive the template `Content/Scripts` tree. Packaging treats scripts as data, preserves nested relative paths, and writes every safe in-root `.lua` file to `ScriptManifest.txt`; inclusion is not limited to scripts referenced by the current world.

Create an Actor script from **Content Browser → New → Lua Script**, its empty-space context menu, or **Create & Assign** in Script Component details. Project Settings → Script Subsystems has **New script** for the subsystem template. The dialog creates a new file under `Content/Scripts`, never overwrites an existing file, and can open the result in an editor.

Editor workflow:

1. Select an Actor in the World Outliner.
2. In Details, choose **+ Add Component → Script Component**. Repeat for multiple attachments.
3. Select `Script [index]`, then drop/choose an existing Script asset or use **Import External .lua...**.
4. Use **Enabled** for persistent configuration, **Clear** to keep an unassigned component, or **Remove Component** to remove the attachment.
5. Save, reopen, and confirm the component paths/order; no Lua runs in edit mode.
6. Press **Play**, observe callbacks, then **Stop**. Edits to source take effect on the next Play.
7. Generate/package normally. All valid files below `Content/Scripts` are included at their project-relative paths.

## Failure isolation and diagnostics

Every load and callback crosses a protected Lua boundary and restores the VM stack height:

- missing file, syntax error, invalid callback field, or top-level error: report the load failure and create no live instance;
- `BeginPlay` error: release only that instance; it receives neither Tick nor End;
- first `Tick` error: report once and suppress later-frame Tick calls/spam; retain the successfully begun instance until Stop so its `EndPlay` runs exactly once, then release all references; serialized `Enabled` remains unchanged;
- `EndPlay` error: report once, continue later component/Actor shutdown, and release all references;
- missing optional callback: success/no diagnostic.

Attachment diagnostics use this actionable shape:

```text
Lua Actor="ActorName" Component=ScriptComponent[3] Path="Content/Scripts/File.lua" Phase=Tick: Content/Scripts/File.lua:12: message
```

`Component` is the exact zero-based index in `AActor::Components()`, matching the editor's `Script [index]` label. Lua's message and source file/line are retained when Lua provides them; native missing-file failures include every available field even though no Lua line exists. Diagnostic sinks are guarded so logging failure cannot break world progress or cleanup.

## Code map

| Area | Main files |
|---|---|
| Lua include/build ownership | `Engine/Script/LuaInclude.h`, `ThirdParty/Lua/5.4.9`, all three `.vcxproj` files |
| VM and safe libraries | `Engine/Script/UScriptSubsystem.*` |
| binding extension seam | `Engine/Script/FLuaBindingRegistry.*` |
| path and physical containment | `Engine/Script/FScriptPath.*`, `FLuaScriptCache.*` |
| bytecode asset and isolated runtime | `FLuaScriptAsset.h`, `FLuaScriptInstance.*` |
| component/lifecycle dispatch | `UScriptComponent.*`, `Engine/World/AActor.*`, `UWorld.*` |
| world format | `Engine/Serialization/FWorldSerializer.*` |
| assignment/content UI | `Engine/Editor/FEditorScriptWorkflow.cpp`, `FEditorAssetWorkflow.*`, `EditorEngine.cpp` |
| generation/packaging | `Scripts/GenerateProject.ps1`, `Template/Package.ps1`, `Template/Template.vcxproj*` |
| example and tests | `Content/Scripts/ExampleActor.lua`, `Test/Fixtures/Scripts`, `Test/*Script*Test*` |

## Focused verification

Build the integrated Win32 solution first:

```powershell
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find MSBuild\**\Bin\MSBuild.exe | Select-Object -First 1
& $msbuild Engine.sln /m /p:Configuration=Debug /p:Platform=Win32 /clp:ErrorsOnly
```

The complete UCRT64 compile/link/run commands are kept at the top of `Test/LuaSmokeTest.cpp`, `ScriptSubsystemTest.cpp`, `LuaScriptInstanceTest.cpp`, and `ScriptErrorIsolationTest.cpp`. The Engine.lib-backed lifecycle, serialization, editor boot, and workflow tests likewise carry their exact MSVC commands in their file headers.

Verify the package-all-in-root manifest without freezing a project:

```powershell
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Template\Package.ps1 -ProjectDir <generated-project> -ScriptManifestOnly
```

Run the packaging acceptance harness (it generates a project in a path containing spaces and checks `Content/Scripts/ExampleActor.lua`):

```powershell
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Test\ScriptPackagingTest.ps1
```

## World, input, and camera

`Input.IsKeyDown(Key.Space)` and `Input.WasPressed(Key.Space)` read the
world input after game UI consumption. `Input.MousePosition()` returns raw
window-relative coordinates (`x` and `y`); in PIE these are relative to the
editor window, not the viewport. `Input.IsMouseDown(button)` and
`Input.WasMousePressed(button)` use GLFW button indices starting at zero.

`World.Spawn(type, {Location = Vec3(...)})` queues a factory-registered actor
for the end of the frame. Its handle becomes valid after that flush. Calling `:Destroy()` on a still-pending spawn cancels it.
`actor:Destroy()` is also deferred. `World.Find(name)` returns one handle or
nil; `World.FindAll(type)` returns the matching handles. A handle from a
stopped Play session stays invalid when Play starts again.

`Camera.SetLocation(Vec3(...))`, `Camera.SetRotation(Vec3(pitch, yaw, 0))`,
`Camera.LookAt(Vec3(...))`, and `Camera.Follow(actor, offset)` affect the
current Play world. Setting the camera location cancels Follow.

Callbacks may call `Wait(seconds)` to suspend until a later world tick.
`Timer.After(seconds, function() ... end)` schedules a callback that can also
call `Wait`. Pending work is cancelled when its script ends or Play stops.
`Wait` reports an error outside a yieldable script callback, including inside
an event handler. A `Tick` that waits does not suppress later Tick callbacks;
guard against overlap when necessary. Wait is unavailable during EndPlay and
Deinitialize. Timers continue after the script's Tick callback fails. Closing cancelled managed coroutines runs Lua `__close` handlers during teardown, before the script's EndPlay callback; Wait and new timers are unavailable during cancellation, and errors from closing are contained.

`Physics.Raycast(origin, direction, maxDistance, {Ignore = actor})` (the options table is optional) returns nil or a table with
`Actor`, `Location`, `Normal`, and `Distance`. It tests the engine's box and
sphere colliders. An actor script can implement `OnHit(self, other)` to receive
new physics contact pairs on the game thread, once until contact ends and
begins again. `self.Actor:AddForce(Vec3(...))` and
`self.Actor:SetVelocity(Vec3(...))` require a simulated physics body.

`Audio.Play("Audio/file.wav", volume)` loads a PCM 16-bit mono or stereo WAV (including extensible PCM)
beneath `Content`; volume is optional and ranges from 0 to 1. The returned
handle supports `:Stop()` and `:SetVolume(volume)`. Playback is disabled with
`--headless` or when no audio device is available, with one diagnostic; the
same handle operations then safely do nothing. Voices stop with their world.

## Current limitations

- Actor attachments and configured world script subsystems; no Project scripts.
- PIE hot reload polls file modification time and size; a replacement preserving both may not be detected. Game runs load source at session start. Module dependencies are checked once per world interval, with duplicate paths coalesced; a module edit restarts scripts in that world.
- one VM per engine process, not one VM per Actor; state isolation is per-component environments/references.
- Windows/Visual Studio Win32 is the integrated target; UCRT64 tests are standalone GL-free acceptance binaries.
- no click-to-place behavior.

## Properties, modules, UI, levels, and saves

A returned actor table may declare `Properties = { Speed = 90, Enabled = true, Name = "spin", Offset = Vec3(0,0,0), Tint = Color(1,1,1,1) }`. Details discovers these defaults and edits number, boolean, string, Vec3, and Color fields. Numeric literals use floating-point fields even when written as `90`; declare an integer field explicitly with an integer literal as `Count = {Type = "int", Default = 3}`. Old whole-number floating overrides for explicit integer fields are applied as integers. Values are stored in the world and copied to `self` before BeginPlay. Unmatched saved values stay in the world and appear as stale in Details until explicitly removed. Changing or clearing the script path resets its stored values. Renaming a property or changing its type falls back to its new default; only returned tables declare Properties. Reserved callback names and `Actor` cannot be properties. Each script may declare at most 256 properties, names are limited to 128 bytes, strings to 4096 bytes, and the encoded world field to 1 MiB. World loading accepts at most 256 stored entries including stale entries and warns when it skips excess records; encoding beyond 1 MiB fails the world save.

`require("Folder.Module")` reads `Content/Scripts/Folder/Module.lua` through the same physical containment checks as script assets. Each script gets its own cached module instance; compiled bytecode is shared. A module has a neutral global environment: it cannot see `self` or overwrite the calling script's globals, and looks up core APIs and registered services from the script currently calling it. Service tables are read-only proxies from modules; module-level table and function proxies are cached by path, while normal lookup and calls resolve against the active script. `rawget` bypasses proxy lookup and therefore returns nil for proxied fields. A nil module result becomes true. Missing files, cycles, absolute paths, separators and traversal attempts raise errors. `package`, `io`, and `os` remain unavailable.

```lua
local label = UI.AddText("Score: 0", {x=16, y=16, width=180, height=30})
local button = UI.AddButton("Go", {x=16, y=50, width=100, height=30})
local bar = UI.AddProgress(0.5, {x=16, y=84, width=180, height=20})
local image = UI.AddImage("UI/icon.png", {x=16, y=110, width=32, height=32})
label:SetText("Score: 1"); bar:SetPercent(0.75); image:SetVisible(false)
button:OnClicked(function() Log.Info("clicked") end)
Game.LoadLevel("Content/Next.world")
Save.Set("score", 1); local score = Save.Get("score")
```

UI options also accept `anchorX` and `anchorY` (default zero). Buttons consume input; click handlers are synchronous, cannot Wait, and errors do not stop other handlers. Widgets and handlers are removed when their owning script ends. Images must resolve beneath Content. `Game.LoadLevel` queues a Content `.world` for the next frame; PIE retains the editor world. `Save.Set` accepts string, finite number, or boolean values, and `Save.Get` returns nil for an absent key. `Save.Delete(key)` removes one entry and `Save.Clear()` resets the store. Integers round-trip as integers. Limits are 128-byte keys, 4096-byte strings, 1024 keys and a 256 KB file; writes exceeding the limit fail before replacement. Malformed records are skipped with one warning, and the next write repairs the file. Each operation reads or rewrites the file, so avoid using Save every frame. PIE and Game share the project-local `Saved/LuaSave.dat`; a packaged game therefore needs write permission beside its executable.

The sample [Spinner.lua](../../Content/Scripts/Samples/Spinner.lua) rotates its actor, spawns a cube on Space, updates a HUD counter, and flashes an available point light with Wait. Attach it to a mesh actor, optionally adding a PointLight or placing a light named `Light`. Once a script controls Camera, spectator movement stops for that Play session. The editor camera is unaffected after Stop. Built-in spawn types include Cube, Sphere, Plane, Light, DirectionalLight, and EnvLight.
