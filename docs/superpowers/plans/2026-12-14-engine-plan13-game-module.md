# Plan 13: game module DLL, Play build + hot reload, reflection

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** In a generated project, the editor runs as launcher exe + `Engine.dll` + `<Project>.dll`. Pressing Play (or building in Visual Studio) rebuilds only the game DLL, hot-reloads it into the running editor and starts PIE. Reflected C++ properties appear in Details and are saved with the world.

**Architecture:**
- All mutable engine globals live in `Engine.dll`.
- Game code registers through `IGameModule::Startup(FModuleRegistrar&)`, which tags every registration with its module so unload can remove exactly those entries.
- World state crosses a reload only as serializer text. PIE copy and Undo are switched to text so that no live object from an old DLL survives.
- Reflection is hand-registered macros (spec 17 §5) feeding Details and the serializer.

**Tech Stack:** MSVC v143 Win32, `__declspec(dllexport/dllimport)`, `LoadLibraryW`/`FreeLibrary`, MSBuild via `BuildManager`.

**Spec:** `docs/superpowers/specs/engine-refactor/18-game-module-hot-reload.md` (and 17 §5 for the reflection table).

## Global Constraints

- **Game configuration stays monolithic:** one `<Project>-Game.exe` with `GAME_BUILD`. The engine repo's `Engine.sln` Debug/Release (`bin/Engine.lib`, `bin/Test.exe`, standalone tests) stays static, and `ENGINE_API` expands to nothing there.
- **The DLL split exists only in a generated project's Editor configuration:**
  - `bin/<Project>-Editor.exe` (launcher), `bin/Engine.dll`, `bin/<Project>.dll`.
  - `TargetName` stays distinct per role.
  - Editor → Game → Editor → Game incremental builds must keep both outputs.
- **One owner for engine globals:** every engine global listed in spec 18 §2 must exist only in `Engine.dll`, never duplicated in the game DLL. Templates with static locals (`TFactory::table`) move out of line.
- **Registration and the reload sequence:**
  - Game DLL registration happens only in `IGameModule::Startup` via `FModuleRegistrar`, never through static initialisers in the game DLL.
  - Unload removes every factory entry, CVar sink and reflected class owned by that module.
  - Reload never runs while PIE is active. The sequence is exactly spec 18 §7.
  - The loaded file is a copy under `bin/HotReload/`; the build output is never locked.
- **PIE copy and Undo:**
  - PIE copy and Undo use `FWorldSerializer` text.
  - PIE must still preserve hierarchy, ordered components, script configuration and shared meshes, which `CloneActor` preserves today.
- **Reflected properties and serialization:**
  - Reflected properties serialise as `Name=value` inside the component/actor block.
  - Unknown keys are ignored. Missing keys keep defaults.
  - World format version stays 3: reflected keys are additive.
- **Reload failure:** the editor keeps running and restores from the saved text with engine types only, warning about unknown types.
- **Rules carried over:**
  - Builds and gates hold the bus lock `build:MyFirstGameEngineProject`.
  - New engine sources go in all six project/filter files.
  - No executables, scratch projects or images are committed.

## Review Focus

1. A game object survives a reload somewhere other than the world (selection, `gHiddenActors`, Details target, undo, tick registry, CVar sink, render snapshot in flight).
   - Expected: no dangling access.
   - Test: M4 reload-stress with a selected game actor, an open Details panel and an undo history, 20 reloads.
2. The game DLL fails to load or lacks `CreateGameModule`.
   - Expected: the editor survives, the world is restored with engine types, and one clear log line is written.
   - Test: in M4.
3. Saving a world that contains game types, then opening it in an editor without that DLL.
   - Expected: actors load as `AActor`, unknown reflected keys are kept in memory and written back on save (round-trip, no data loss).
   - Test: in M3.
4. The Visual Studio build finishes while PIE is running.
   - Expected: reload is deferred until Stop and then happens once.
   - Test: in M4.
5. Two rapid Play clicks while a build is running.
   - Expected: one build, one reload, one PIE.
   - Test: in M4.

---

### Task M1: ENGINE_API, Engine.dll configuration, single-owner registries

**Model:** terra (broad but mechanical; high effort).

**Files:**
- Create: `Engine/Core/EngineAPI.h` (the macro from spec 18 §4), `Engine/Core/FModuleRegistrar.h/.cpp`, `Engine/Core/IGameModule.h`.
- Modify:
  - `Engine/Serialization/FArchive.h:80-118` (`TFactory` table out of line, explicitly instantiated in a .cpp, plus `Unregister`);
  - `Engine/Core/FConsoleManager.h/.cpp` (sink handle and `UnregisterSink`);
  - public engine headers that game code uses (`AActor`, `UActorComponent`/`USceneComponent` and subclasses, `UWorld`, `UScene`, `ACamera`, `FInputState`, `FConsoleManager`, `FArchive`/factories, `FWorldSerializer`, `UMesh`, `UMaterial`, `UScriptComponent`, subsystems, math utilities, `RenderingThread` queries): add `ENGINE_API`;
  - `Engine.vcxproj` (new configuration `EditorDLL|Win32`: DynamicLibrary, `ENGINE_DLL_EXPORT`, `/wd4251 /wd4275`, output `bin/Engine.dll` with its import library named `bin/EngineDll.lib` (never `bin/Engine.lib`, which stays the static library for Test.exe and standalone tests), intermediate dir separate from Debug).

**Interfaces (produces):**
```cpp
using FModuleHandle = void*;                         // HMODULE; nullptr = engine itself
template<class Base> class TFactory {                // table lives in Engine.dll
public:
  using Creator = Base* (*)();
  static ENGINE_API void Register(const std::string& type, Creator, FModuleHandle owner = nullptr);
  static ENGINE_API void UnregisterModule(FModuleHandle owner);
  static ENGINE_API Base* Create(const std::string& type);
  static ENGINE_API bool Has(const std::string& type);
};
class ENGINE_API FModuleRegistrar {
public:
  explicit FModuleRegistrar(FModuleHandle owner);
  template<class T> void RegisterActor(const char* type);      // -> TFactory<AActor>
  template<class T> void RegisterComponent(const char* type);  // -> TFactory<UActorComponent>
  FConsoleSinkHandle AddConsoleSink(std::function<void(const std::string&)>);
  void RegisterClassInfo(FClassInfo*);                          // M3 fills this in
  void UnregisterAll();                                         // everything this owner added
};
class IGameModule { public: virtual ~IGameModule() = default;
  virtual void Startup(FModuleRegistrar&) = 0; virtual void Shutdown() {} };
#define IMPLEMENT_GAME_MODULE(T) extern "C" __declspec(dllexport) IGameModule* CreateGameModule() { return new T(); }
// GAME_BUILD / static: IMPLEMENT_GAME_MODULE instead defines IGameModule* CreateGameModuleStatic(),
// which Engine calls directly.
```

- [ ] **Step 1: Write the failing tests** in `Test/ModuleRegistrarTest.cpp` (standalone):
  - `Factory_UnregisterModuleRemovesOnlyOwned`: owner A registers "Foo", owner B registers "Bar". `UnregisterModule(A)` leaves `Has("Foo")` false and `Has("Bar")` true. Engine types such as "PointLight" are untouched.
  - `ConsoleSink_Unregister`: a removed sink is not called.
  - `Registrar_UnregisterAll`: actor, component and sink are all gone.
  - `Factory_ReRegisterAfterUnload`: register, unregister, register again → `Create` works.
- [ ] **Step 2:** Run the standalone tests. They fail.
- [ ] **Step 3: Implement.** Engine's own `REGISTER_*` macros keep working with owner `nullptr`.
- [ ] **Step 4: Build `Engine.sln` Debug** (static, unchanged behaviour). Then build `Engine.vcxproj /p:Configuration=EditorDLL`, which produces `bin/Engine.dll`.
  - Run `dumpbin /exports bin/Engine.dll | findstr AActor`: AActor symbols must be present.
  - Standalone matrix, ScriptPackagingTest and the existing Vulkan smoke must still pass.
- [ ] **Step 5: Commit.**

### Task M2: PIE copy and Undo through serializer text

**Model:** terra.

**Files:**
- Modify: `Engine/Editor/EditorEngine.cpp`:
  - `CopyWorld` / `CloneActor` at :461-588 → `FWorldSerializer` round-trip;
  - `PushUndo`/`Undo`/`Redo` at :220-260 store `std::string`;
  - editor raw-pointer holders (selection, `gHiddenActors` at `FEditorPanels.cpp:117-121`, Details target) are re-resolved by actor name and index after a world swap.
- Modify: `Engine/Editor/EditorEngine.h:72` (comment and types).
- Test: `Test/EditorWorldCopyTest.cpp` (standalone), plus the existing editor smoke.

**Interfaces (produces):**
```cpp
std::unique_ptr<UWorld> EditorEngine::CopyWorldViaText(const UWorld& src);  // used by PIE and undo restore
struct FEditorSelectionMemo { std::vector<std::string> selectedNames, hiddenNames; std::string detailsTarget; };
FEditorSelectionMemo EditorEngine::RememberSelection() const;
void EditorEngine::RestoreSelection(const FEditorSelectionMemo&);
```

- [ ] **Step 1: Write the failing tests.**
  - `PieCopy_PreservesHierarchyOrderScriptsMeshSharing`: build a world with a parent/child actor, 3 ordered components, a ScriptComponent (path, enabled, order) and two actors sharing one `UMesh`. Copy it. Compare structure field by field, and check that the shared mesh pointer is the same in the copy.
  - `PieCopy_UnknownRegisteredTypeSurvives`: register test type "TestSpinner" (owner test), place it, copy → the type is preserved.
  - `Undo_TextSnapshotsRestore`: move an actor and Undo. The position is restored and selection is re-resolved by name.
  - `Undo_NoLiveWorldsHeld`: after 10 pushes, the count of live `UWorld` objects (via `UWorld.cpp:19` counter) is 1.
- [ ] **Step 2:** Run the tests. They fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run the gates.**
  - Build, standalone, packaging.
  - RunVulkanSmoke editor captures, unchanged.
  - Time Undo on `Content/Samples/Batch2Showcase.world`: report milliseconds per push and per restore.
- [ ] **Step 5: Commit.**

### Task M3: Reflection table, auto Details, serialized properties

**Model:** terra.

**Files:**
- Create: `Engine/Core/Reflection/FClassInfo.h/.cpp` (registry), `Engine/Core/Reflection/ReflectMacros.h`, `Engine/Editor/UI/FReflectedDetails.h/.cpp`.
- Modify:
  - `Engine/Serialization/FWorldSerializer.cpp` (write and read reflected props per actor and component; keep unknown keys in a per-object `std::map<std::string,std::string> unknownProps` and write them back);
  - `FEditorPanels.cpp` Details: after the hand-written sections, draw reflected props not already covered.

**Interfaces (produces):**
```cpp
enum class EPropType { Float, Int, Bool, Vec3, Color, String };
enum EPropFlags : uint32_t { PF_Editable = 1, PF_Saved = 2, PF_Script = 4 };
struct FPropInfo { const char* name; EPropType type; size_t offset; uint32_t flags;
                   void (*onChanged)(void* self); };
struct FClassInfo { const char* name; const char* parent; std::vector<FPropInfo> props; };
ENGINE_API const FClassInfo* FindClassInfo(const std::string& typeName);   // walks parent chain via props lookup helpers
ENGINE_API std::vector<const FPropInfo*> AllProps(const std::string& typeName); // own + inherited
// REFLECT_BEGIN(Class, ParentClass) PROP(member, flags) PROP_CB(member, flags, callback) REFLECT_END()
// Engine classes: static registration (owner nullptr). Game classes: REFLECT_* defines a
// function FClassInfo* Class::StaticClassInfo(); the module calls registrar.RegisterClassInfo(...)
```
- Type deduction is a `TypeOf<T>()` template: `float`→Float, `int`→Int, `bool`→Bool, `glm::vec3`→Vec3, `FLinearColor` or `glm::vec4`→Color, `std::string`→String. An unsupported type is a `static_assert`.

- [ ] **Step 1: Write the failing tests** in `Test/ReflectionTest.cpp`:
  - `Prop_OffsetReadWrite`: a test class with `PROP(Speed)` → write 3.5 via the table → the member equals 3.5.
  - `Prop_InheritedVisible`: the derived class lists the parent's props first.
  - `Serialize_ReflectedRoundTrip`: save with `Speed=3.5` and `Tint=(1,0,0,1)`, load → equal.
  - `Serialize_UnknownKeysPreserved`: load text with `Ghost=7` for an unknown prop and save again → `Ghost=7` is still present.
  - `Serialize_MissingKeysKeepDefault`.
  - `OnChanged_Called`: set through the table → the callback runs once.
  - `Unregister_ModuleClassesGone`.
- [ ] **Step 2:** Run the tests. They fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4:** Reflect two engine classes as proof: `APointLight`/`PointLightComponent` (`Intensity`, `AttenuationRadius`) without changing their existing Details UI, which must not draw them twice.
- [ ] **Step 5:** Run the gates (as M2). Existing world files load byte-identically. Saving adds only the reflected keys.
- [ ] **Step 6: Commit.**

### Task M4: Game module host, project topology, Play/VS hot reload

**Model:** terra (high effort). This is the riskiest task, so review uses the strongest reviewer.

**Files:**
- Create: `Engine/Framework/FGameModuleHost.h/.cpp`, `Engine/Framework/FDllWatcher.h/.cpp`, `Template/Launcher/main.cpp`, `Template/Launcher/Launcher.vcxproj`, `Template/Source/SampleRotator.h/.cpp` (the `ARotatingCube`-style sample: `PROP(Speed)`, `PROP(Axis)`, rotates in Tick).
- Modify:
  - `Template/Template.vcxproj` + `.filters` (Editor: DynamicLibrary `<Project>.dll`, `ENGINE_DLL_IMPORT`, links the `EngineDll.lib` import library, no engine sources; Game: Application as today plus `Source/**` and `CreateGameModuleStatic` call);
  - `Template/main.cpp` (Game role only);
  - `Engine/Framework/Engine.cpp` (`RunEditor` entry exported from Engine.dll);
  - `Scripts/GenerateProject.ps1` (solution with Engine (EditorDLL/Game-static configs), Launcher and the project; fix the `Source/main.cpp` comment at :13);
  - `Template/Package.ps1` (packages the Game exe only, no DLLs from HotReload);
  - `EditorEngine.cpp`: extend U0's Play flow to build `/t:<Project>`, reload when the DLL changed, then PIE. Build Engine menu → "Restart the editor to apply engine changes".

**Interfaces:**
- Consumes M1 (`FModuleRegistrar`, `IGameModule`), M2 (`CopyWorldViaText`, selection memo) and M3 (`RegisterClassInfo`).
- Produces:
```cpp
class ENGINE_API FGameModuleHost {
public:
  bool Load(const std::filesystem::path& builtDll);   // copy to bin/HotReload/<stem>-<n>.dll (+pdb), LoadLibraryW, CreateGameModule, Startup
  void Unload();                                      // Shutdown, registrar.UnregisterAll, delete, FreeLibrary
  enum class EReloadResult { Unchanged, Reloaded, BuildFailed, LoadFailed };
  EReloadResult ReloadIfChanged(EditorEngine&);       // spec 18 §7 steps 3a–3g
  uint64_t LoadedStamp() const;                       // last-write time of the built dll that is loaded
};
```

- [ ] **Step 1: Write the failing tests.**
  - `Test/GameModuleHostTest.cpp` (standalone, builds two tiny test DLLs `TestGameA.dll` and `TestGameB.dll` with `cl /LD` in the test script, each registering "TestSpinner" with a different `Speed` default):
    - `Load_RegistersTypes`;
    - `Unload_RemovesTypes`;
    - `Reload_SwapsBehaviour`: the world text with a TestSpinner survives A→B and the default comes from B for new spawns;
    - `MissingEntryPoint_Fails`: the editor-side host stays usable;
    - `HotReloadCopy_SourceNotLocked`: after Load, the built DLL can be overwritten.
  - Add the cases from Review Focus 1, 4 and 5 using a minimal `EditorEngine` test harness, or document why one is covered by the M5 gate instead.
- [ ] **Step 2:** Run the tests. They fail.
- [ ] **Step 3: Implement the host, watcher, topology and Play flow.**
- [ ] **Step 4: Gate.** Generate a scratch project under `C:\Users\kk409\Documents\Konkuk\Common\Test\`:
  - build Editor;
  - run the editor, place the sample actor, save;
  - edit `SampleRotator.cpp` (change the axis) with a script while the editor runs;
  - trigger Play through the test hook `--auto-play-after-reload`: log shows build → reload → PIE, and a capture shows the new rotation;
  - build Game → `<Project>-Game.exe --game <world> --capture` works;
  - Package works;
  - delete the scratch project.
- [ ] **Step 5: Commit.**

### Task M5: Reload stress, docs, hands-on

**Model:** conductor runs the gates; terra fixes.

- [ ] Reload stress: 20 automated reloads (alternate two source variants) with a selected game actor, an open Details panel and 10 undo steps.
  - No crash.
  - The private-bytes trend is flat within 10%.
  - Vulkan validation errors = 0.
- [ ] Docs:
  - README (C++ game code, Play/VS reload, `PROP`);
  - spec 18 status;
  - repo `CLAUDE.md` topology paragraph (through the conductor, needs user approval).
- [ ] Hands-on in the real editor (SendInput fallback):
  - add `PROP(Color)` to the sample and build in VS → Color appears in Details;
  - change it and save → it is in the world file;
  - Play after a code edit → the behaviour changes;
  - break the build → Play stops with the error.

---

## Model assignment and resources

| Task | Model | Why |
|---|---|---|
| M1 | terra, high | Wide mechanical export and registry change |
| M2 | terra | Editor state plumbing with clear parity tests |
| M3 | terra | Self-contained table and serializer work |
| M4 | terra, high | Module host and topology; reviewed by the strongest reviewer |
| Review | Claude opus subagent | Formal review per bundle |
| Recheck | opus + terra | Different provider |

- **Order:** serial M1 → M2 → M3 → M4 → M5.
- **Start condition:** M1 starts after plan 12 bundle A (U0 + U1) is reviewed, because they share `Engine.cpp`, `FEngineLoop.cpp` and the project files.
- **Bundles:** A' = M1 + M2, B' = M3, C' = M4 + M5.
- **Then:** plan 12 bundles B and C continue on top. Their new classes get `ENGINE_API`.
