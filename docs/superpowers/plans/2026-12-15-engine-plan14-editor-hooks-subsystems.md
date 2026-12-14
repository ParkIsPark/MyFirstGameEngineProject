# Editor hooks and game subsystems Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Let a user place game C++ classes from editor menus, open scripts and code from the editor, write custom C++ world subsystems in the game DLL, and run Lua files as subsystems configured in Project Settings.

**Architecture:** Editor menus read the factory registries (owner = game module) instead of fixed lists. `UWorldSubsystem` instances are created per world from classes registered through `FModuleRegistrar`, torn down before a game-DLL unload and recreated after. A built-in `UScriptWorldSubsystem` runs each Lua file listed in Project Settings with the same isolation and failure rules as `UScriptComponent`.

**Tech Stack:** C++17 Win32, VS2022, Vulkan editor, Dear ImGui, Lua 5.4.9, existing reflection (`REFLECT_BEGIN`/`PROP`) and `FGameModuleHost`.

**Spec:** user request 2026-12-15 (thread): "1번 2번 그 순서로, 다 추가해" after the proposal: (0) Add Actor/Component game classes, `.lua` open, Open in Visual Studio; (1) C++ custom subsystems; (2) script subsystems set in Project Settings. Background: `docs/superpowers/specs/engine-refactor/17-lua-scripting.md` (layers, `UScriptWorldSubsystem`), `18-game-module-hot-reload.md` (§7 reload sequence).

## Global Constraints

- Win32, C++17, serial MSBuild with `/FS`; Debug, EditorDLL, standalone matrix, ScriptPackagingTest, Vulkan smoke (validation 0) are the regression gates.
- New engine sources go into all six project/filter files; public classes used by game code carry `ENGINE_API`.
- Game DLL registers through `FModuleRegistrar` only (owner-tagged); `REGISTER_*` macros stay forbidden in game DLLs.
- Nothing from an unloaded game DLL may be reachable after `FreeLibrary` (spec 18 §7): subsystem instances, Lua tables/closures installed by the module, menu entries holding factory pointers.
- Lua rules unchanged: safe libraries only, paths physically under `Content/Scripts`, failures stay local (Begin failure disables, Tick failure suppresses later ticks, End runs once). Lua bindings stay `Engine.Log` plus whatever a module registers; this plan adds no new engine bindings.
- Subsystem settings that ship with the game go to `Config/GameSettings.ini` (packaged); editor-only preferences stay out of it.
- Do not commit executables, captures, generated projects, `.superpowers/`, `Content/Samples/`.

## Review Focus

1. Hot reload while a game subsystem exists (editor world and after PIE): old instance deinitialized and deleted before unload, new one created after, its PROP settings restored.
2. A subsystem or script subsystem that throws/errors in Initialize or Tick: world keeps running, error logged once with name and phase, Deinitialize still runs for initialized ones.
3. Project Settings list edited during PIE: locked like world settings; changes apply on next Play.
4. Game-class menu entries after the module failed to load or was unloaded: entries disappear, no stale factory call.
5. Opening `.lua`/`.cpp`/`.sln` when no association or no VS installed: clear status message, no crash or blocking.

---

### Task E1: Editor hooks — game classes in menus, open scripts and code

**Files:** `Engine/Editor/UI/FEditorPanels.cpp` (Add Actor toolbar ~243, outliner AddActorMenu ~375, Add Component ~1250), `Engine/Editor/UI/FEditorContentBrowser.cpp`, `Engine/Core/Reflection/FClassInfo.h` (source file), `Engine/Core/FModuleRegistrar.h`, factory headers; Test: `Test/WidgetCoreTest.cpp`-style standalone `Test/EditorClassMenuTest.cpp` or extend an existing standalone test.

**Interfaces:**
- Produces: `std::vector<FFactoryEntryView> FActorFactory::EntriesOwnedBy(FModuleHandle)` (and for components) returning type name + display name; `FClassInfo::sourceFile` (set by `REFLECT_BEGIN` from `__FILE__`); `bool OpenWithShell(const std::filesystem::path&, std::string& status)`; `bool OpenInVisualStudio(const std::filesystem::path& sln, const std::filesystem::path* file, std::string& status)`.

- [ ] Add Actor (toolbar and outliner) and Add Component get a "Game" section listing types registered by the current game module (sorted by display name; empty → disabled "(no game classes)"). Spawn path is the same as engine types (`AddActor` by type name; component attaches like Post Process Component), with undo. List is rebuilt from the registry each time the popup opens, so reload/unload updates it.
- [ ] Content Browser: double-click on `.lua` (and right-click `Open`) opens with the shell default; failure sets `cbStatus_`. Other assets keep current behaviour.
- [ ] Toolbar/File menu `Open in Visual Studio` (generated project only, disabled otherwise): opens `<Project>.sln` via `devenv /edit` if found through vswhere, else shell-open the `.sln`; when a game actor is selected and its class info has `sourceFile`, open that file too (and the matching `.h` if present).
- [ ] Test: registry entries by owner appear/disappear across `UnregisterAll`; `sourceFile` is set for a reflected fixture class; shell helpers return false with status for a missing file.
- [ ] Gates + scratch project: place `ARotatingCube` via the Game menu by a test hook that drives the same function the menu calls; capture shows it.
- [ ] Commit.

### Task S1: C++ custom world subsystems

**Files:** Create `Engine/Framework/UWorldSubsystem.{h,cpp}`, `Engine/Framework/FWorldSubsystemCollection.{h,cpp}`; modify `Engine/World/UWorld.{h,cpp}`, `Engine/Core/FModuleRegistrar.h`, `Engine/Editor/EditorEngine.cpp` (reload §7, Project Settings), `Engine/Framework/GameEngine.cpp`, `Template/Source/` (sample subsystem); Test: `Test/WorldSubsystemTest.cpp` (standalone) + `Test/GameModuleHostFixtures` extension.

**Interfaces:**
- `class ENGINE_API UWorldSubsystem { virtual bool ShouldCreateSubsystem(EWorldKind) const { return true; } virtual void Initialize(UWorld&); virtual void Deinitialize(); virtual void OnWorldBeginPlay(); virtual ~UWorldSubsystem(); };` `class ENGINE_API UTickableWorldSubsystem : public UWorldSubsystem { virtual void Tick(float dt); };` `EWorldKind { Editor, PIE, Game }`.
- `template<class T> void FModuleRegistrar::RegisterWorldSubsystem(const char* typeName)` (owner-tagged; engine uses a static engine owner).
- `template<class T> T* UWorld::GetSubsystem() const`.

- [ ] Collection created when a world is created, after actors load; `ShouldCreateSubsystem` per kind (default: PIE and Game true, Editor false unless overridden); Initialize in registration order, Deinitialize reverse, before actor EndPlay teardown completes; tickables tick on the game thread after world tick.
- [ ] Failures: exception/false in Initialize → logged once (type, phase), instance not ticked, Deinitialize skipped for it; Tick exception → logged once, ticking suppressed.
- [ ] Hot reload: before unload, collections of every live world deinitialize and delete instances owned by the module; after load, recreate and initialize. Registration removed by `UnregisterAll`.
- [ ] Settings: reflected PROPs of a subsystem class shown in Project Settings → new "Subsystems" tab (reuse `FReflectedDetails`), stored in `Config/GameSettings.ini` section `[Subsystem.<TypeName>]`, applied before Initialize; locked during PIE.
- [ ] Sample: `Template/Source/ScoreSubsystem.{h,cpp}` (`UScoreSubsystem : UTickableWorldSubsystem`, `PROP(float, PointsPerSecond)`), registered in `GameModule.cpp`; `ARotatingCube` reads it via `GetSubsystem` only if present (no hard dependency).
- [ ] Tests: lifecycle order, kind filter, failure isolation, reload removal/recreate with settings preserved (fixture DLL A/B), packaged Game reads settings.
- [ ] Gates + scratch project Play + Game run. Commit.

### Task S2: Script subsystems from Project Settings

**Files:** Create `Engine/Script/UScriptWorldSubsystem.{h,cpp}`; modify `Engine/Script/UScriptSubsystem.*`, `FLuaScriptInstance.*` if a non-component host is needed, `Engine/Editor/EditorEngine.cpp` (Project Settings list), `Engine/Framework/GameEngine.cpp`, `Template/Package.ps1`/`Test/ScriptPackagingTest.ps1`; Test: `Test/ScriptWorldSubsystemTest.cpp`; sample `Content/Scripts/ScoreLog.lua` in the template.

**Interfaces:**
- `UScriptWorldSubsystem : UTickableWorldSubsystem` (engine-registered) reads `[ScriptSubsystems] Scripts=Scripts/A.lua;Scripts/B.lua` from `Config/GameSettings.ini`.
- Script contract: file returns a table; optional `Initialize(self)`, `Tick(self, dt)`, `Deinitialize(self)`; `self` is a per-script table; same environment isolation as script components.

- [ ] Project Settings → "Script Subsystems" list: add (picker/drop of `.lua` under Content/Scripts with the same path validation as Assign Script), remove, reorder; locked during PIE; saved to GameSettings.ini.
- [ ] Runtime: created for PIE and Game worlds; each script instance isolated; failure rules identical to components (Initialize failure disables, Tick failure suppresses, Deinitialize once); diagnostics carry `ScriptSubsystem`, path, phase, Lua message/location. Lua VM reset on game-DLL reload (from plan 13) recreates script subsystems after reload.
- [ ] Packaging includes listed scripts (already under Content/Scripts) and GameSettings.ini; ScriptPackagingTest asserts.
- [ ] Docs: README sections "World subsystems (C++)" and "Script subsystems"; spec 17 status line for the subsystem layer; CLAUDE.md scripting paragraph change proposed in `.superpowers/sdd/plan14-editor-subsystems/claude-md-proposal.md` (not edited).
- [ ] Tests: order, isolation between two scripts, each failure phase, PIE lock, packaged Game runs a script subsystem (log line).
- [ ] Gates + scratch project PIE log shows `Initialize`/`Tick` from the sample script. Commit.

## Model assignment and resources

| Task | Model | Why |
|---|---|---|
| E1 | terra | multi-file editor UI + registry plumbing, clear spec |
| S1 | terra | lifecycle/reload integration, same author as plan 13 reload path |
| S2 | terra | scripting runtime follows existing component patterns |
| Reviews | opus subagent (formal), opus + sol recheck | provider diversity |

Serial: one implementer at a time (all touch EditorEngine.cpp). Build lock `build:MyFirstGameEngineProject` for every build/run. Review bundles: E1; S1+S2.

## Hands-on check (after S2)

In a scratch generated project: Add Actor → Game → RotatingCube; Open in Visual Studio opens the sln and SampleRotator.cpp; double-click a `.lua` opens it; add ScoreSubsystem PROP in Project Settings, Play, log shows it ticking; add ScoreLog.lua to Script Subsystems, Play, log shows Initialize/Tick.
