# Lua bindings (sol2) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make a small game writable in Lua alone: scripts move actors, read input, react to collisions, play sounds, drive the camera, spawn/destroy/find actors, wait with coroutines, use the game UI, change levels and save, with `Properties` editable in Details.

**Architecture:** sol2 (header-only, MIT) on the existing Lua 5.4.9 VM. Each C++ subsystem installs its own Lua table through `FLuaBindingRegistry` (service modules). Actors cross into Lua as handle userdata (id + generation), never raw pointers. The game-script layer is plan 14 task S2's `UScriptWorldSubsystem`; this plan adds its callbacks and the event bus. Game-DLL modules can add tables through `FModuleRegistrar::RegisterLuaBinding` (owner-tagged, reset on reload).

**Tech Stack:** C++17 Win32, Lua 5.4.9 (vendored), sol2 v3.3.x single header from the official GitHub release, existing reflection (`REFLECT_BEGIN`/`PROP`), game UI (plan 12).

**Spec:** `docs/superpowers/specs/engine-refactor/17-lua-scripting.md` (§4 layers, §6 runtime, §7 target script, §8 table, §9 stages). User decision: use sol2; conductor decides the rest (rulings below).

## Rulings on spec 17 §10 open questions

- sol2: yes (user). Vendored under `ThirdParty/sol2/` with its LICENSE and version noted in README provenance.
- Game UI: the full 08 runtime already exists (plan 12); Lua gets a thin binding over it (no separate Lua-only HUD).
- Hot reload state: keep `Properties` values only; instance tables restart (BeginPlay runs again). Lua VM reset on game-DLL reload stays.
- Reflection route: sol2 hand bindings now; reflected `PROP`s of C++ classes are exposed generically through `FClassInfo` (read/write by name) so game C++ classes are reachable without extra binding code.

## Global Constraints

- Safe libraries only (base, coroutine, table, string, math, utf8); `io/os/package/debug/dofile/loadfile` stay unavailable; own `require` loads only from `Content/Scripts` with the existing physical-path/reparse checks.
- Scripts change only PIE/Game worlds, never the editor world.
- All Lua calls on the game thread; transform setters keep `IsInGameThread()`.
- Failures stay local with diagnostics (Actor/ScriptComponent index or ScriptSubsystem, path, phase, message, `luaL_traceback`); a destroyed-actor access is a Lua error, never a crash.
- Spawn/destroy requested from Lua are deferred to end of frame.
- No raw C++ pointer stored in Lua; handles validated on every access.
- Bindings from a game DLL are removed and the VM reset before `FreeLibrary` (plan 13 rule).
- Six project/filter files; `ENGINE_API`; standalone tests; Debug, EditorDLL, standalone, packaging, Vulkan smoke gates.
- Update the repo CLAUDE.md scripting paragraph ("Engine.Log only") — propose text in `.superpowers/sdd/plan15-lua/claude-md-proposal.md`; the conductor applies it after user approval.

## Review Focus

1. Lua holds an actor handle across that actor's destruction, PIE stop, or a game-DLL reload: error, not crash.
2. A script spawns/destroys inside Tick or a collision callback: deferred, no iterator invalidation.
3. Coroutine `Wait` running when PIE stops: cleaned up, no resume into a dead world.
4. `require` cycles, missing module, path escape attempts (`..`, absolute, symlink): clear error.
5. Script error inside an event-bus handler or UI button callback: isolated to that handler; others still run.

---

### Task L1: sol2 + core types + service-module structure

**Files:** `ThirdParty/sol2/` (single header + LICENSE), `Engine/Script/FLuaBindingRegistry.*` (sol-based installers), new `Engine/Script/Bindings/LuaCoreBindings.cpp` (Vec3, Quat, Color, Transform, Time, Log), `Engine/Script/FLuaActorHandle.{h,cpp}`, `UScriptComponent`/`FLuaScriptInstance` (instance `self.Actor`); Test: `Test/LuaBindingTest.cpp`.

- [ ] Vendor sol2 (official release asset; record version + SHA256 in README provenance). Compile with `SOL_ALL_SAFETIES_ON=1`, `SOL_USING_CXX_LUA=0`, existing Lua include path.
- [ ] Types: `Vec3` (+,-,*,/, dot, cross, length, normalize, tostring, ==), `Quat` (fromEuler, *, rotate), `Color`, `Transform` (Location/Rotation/Scale read/write on the actor through the handle). `Time.Delta`, `Time.Now`. `Log.Info/Warn/Error` (keep `Engine.Log`).
- [ ] Actor handle userdata: `Name`, `Transform`, `GetComponent(type)`, `IsValid()`; component handles for PointLight (Intensity, Color, AttenuationRadius), Mesh (Visible), generic reflected `PROP` get/set via `FClassInfo` by name (`actor:Get("Speed")`, `actor:Set("Speed", 2)`).
- [ ] Test + gate: Lua script rotates a cube (spec 17 §9.1 completion criterion) in a headless Game run; capture differs between frames 1 and 60.

### Task L2: Game script callbacks + event bus

**Files:** `Engine/Script/UScriptWorldSubsystem.*` (from plan 14 S2), new `Engine/Script/FLuaEventBus.{h,cpp}`; Test: `Test/LuaBindingTest.cpp`.

- [ ] Script subsystem tables get `OnStart`, `Tick`, `OnActorSpawned`, `OnActorDestroyed`, `OnLevelLoaded` in addition to S2's Initialize/Deinitialize.
- [ ] `Events.On(name, fn)` returns a token, `Events.Off(token)`, `Events.Emit(name, ...)`; handlers from destroyed scripts removed automatically; handler errors isolated.

### Task L3: Input, physics, audio, camera, world, coroutines

**Files:** `Engine/Script/Bindings/LuaInputBindings.cpp`, `LuaPhysicsBindings.cpp`, `LuaAudioBindings.cpp`, `LuaCameraBindings.cpp`, `LuaWorldBindings.cpp`, `Engine/Script/FLuaScheduler.{h,cpp}`; Test.

- [ ] `Input.IsKeyDown(Key.X)`, `WasPressed`, mouse position/buttons, `Key` enum table; respects game-UI consumption (text box focus).
- [ ] Physics: `OnHit(self, other)` callback from collision events, `Physics.Raycast(origin, dir, maxDist)` → hit table, `actor:AddForce/SetVelocity` when simulating.
- [ ] Audio: `Audio.Play(path[, volume])` → handle with `Stop`, `SetVolume`; paths under Content.
- [ ] Camera: `Camera.SetLocation/SetRotation/LookAt`, `Camera.Follow(actor, offset)`.
- [ ] World: `World.Spawn(type, {Location=...})` (deferred, returns handle valid next frame), `actor:Destroy()` (deferred), `World.Find(name)`, `World.FindAll(type)`.
- [ ] `Wait(sec)` inside callbacks via coroutine + scheduler; cancelled on PIE stop/actor destroy; `Timer.After(sec, fn)`.

### Task L4: Game UI binding

**Files:** `Engine/Script/Bindings/LuaUIBindings.cpp`; Test.

- [ ] `UI.AddText/AddButton/AddProgress/AddImage` on the viewport canvas with anchors; returns widget handles (`SetText`, `SetPercent`, `SetVisible`, `OnClicked(fn)`); widgets created by a script are removed when the script ends or PIE stops.

### Task L5: Levels, save, Properties, require, hot reload

**Files:** `Engine/Script/Bindings/LuaGameBindings.cpp`, `FLuaScriptInstance.*`, `Engine/Editor/UI/FEditorPanels.cpp` (script Properties in Details), `FWorldSerializer` (save Properties), `Engine/Script/FLuaRequire.{h,cpp}`; Test.

- [ ] `Game.LoadLevel("Content/X.world")` (deferred to frame end; PIE keeps editor world untouched).
- [ ] `Save.Set/Get(key, value)` small key-value store in a per-project save file (string/number/bool only).
- [ ] `Module.Properties = {Speed=90}` → shown in Details under the Script Component, saved in the world, applied to `self` before BeginPlay; types number/bool/string/Vec3/Color.
- [ ] `require("Folder.Mod")` from Content/Scripts only, cached per session, cycle detection.
- [ ] Hot reload of `.lua` during PIE: changed file reloads; instance restarts with Properties kept (ruling).
- [ ] Docs: `docs/scripting/lua-actor-scripting.md` API reference, README section, spec 17 status, sample `Content/Scripts/Samples/Spinner.lua` matching spec 17 §7, CLAUDE.md proposal file.

## Model assignment and resources

| Task | Model | Why |
|---|---|---|
| L1–L5 | terra | follows existing script runtime patterns; one implementer, serial |
| Reviews | opus subagent formal per bundle; opus + sol recheck | provider diversity |

Bundles: (L1+L2), (L3), (L4+L5). Build lock `build:MyFirstGameEngineProject`. Headless runs only while the user is at the PC (no screen control).

## Hands-on check (after L5)

Scratch generated project: attach `Spinner.lua` to a cube, set Speed in Details, Play → cube spins, Space spawns cubes, HUD shows a counter, `Wait` flashes a light; edit the script during PIE → reload keeps Speed.
