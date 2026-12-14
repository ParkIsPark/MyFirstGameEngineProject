# Plan 12 (spec 08): in-game UI runtime implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build the runtime of the in-game UI from spec 08: `FWidgetApplication` plus the stage 1 and stage 2 widgets. It is drawn with one SDF quad shader on Vulkan, in game mode and in editor PIE, and gets input before the game does.

**Architecture:**
- `FWidgetApplication` is self-contained, with its own clock. The engine loop ticks it after the world tick: input routing, then widget tick, then layout, then paint. Paint produces an immutable `FWidgetDrawList`.
- The draw list travels to the render thread as a `shared_ptr` copy, the same way ImGui draw data does.
- **Game mode:** a separate swapchain pass draws the list after the scene and before present.
- **PIE:** the list is drawn into the viewport texture after post-processing.
- Every element is a quad shaded by one SDF fragment shader (rect, rounded rect, circle, ring, border, image, glyph), batched by texture.

**Tech Stack:** C++17 Win32, Vulkan RHI (global shader + `FRHIGraphicsPipelineDesc`), GLSL 450 for Vulkan, GLSL 330 string for GL, `imstb_truetype.h` (vendored with ImGui), stb_image.

**Spec:** `docs/superpowers/specs/engine-refactor/08-game-ui.md`

## Global Constraints

- `FWidgetApplication::Tick()` takes no delta. It measures real time with `glfwGetTime()` and clamps the delta to 0.1 s. World pause and time dilation do not affect it (spec 08 ①).
- Tick order: input routing (hit test, top widget first) → widget Tick → layout (anchors, offsets, sizes) → `OnPaint` → draw list.
- `UWidget` combines the roles of Slate `SWidget` and UMG `UWidget`. There is no two-layer split.
- Input virtuals return `bool handled`:
  - Mouse events bubble from leaf to root and stop when handled.
  - Keys go to the focused widget's path.
  - Only unhandled input reaches the game.
- `OnClicked` exists only on `UButton`. It fires only when press and release happen on the same button.
- Widget hierarchy exactly as in spec 08. No curve widgets.
- Every element is drawn by one SDF quad shader: distance `length(pos) - r` with `smoothstep` antialiasing. Elements are batched by texture.
- UI is drawn at native window resolution, outside the scene render graph in game mode.
- With no widgets on screen, the UI pass records nothing. All existing reference images and hashes stay byte-identical. RT off must not touch any ray backend; the UI pass never does.
- GL (deprecated): same RHI pass with a GLSL 330 string in `Description()`. If that proves costly, GL draws nothing and logs one warning. Decide in U2 and record the decision in spec 08.
- Lua is not connected. `FLuaBindingRegistry` stays `Engine.Log` only (spec 17 covers bindings).
- Out of scope, as later stages: the widget editor, widget asset save/load, Lua binding.
- New sources go in all six project/filter files. New shaders go in `Shaders/Vulkan/manifest.json`. The game configuration must compile (`GAME_BUILD`): do not depend on `FUIApplication.cpp`, which is editor-only.

## Review Focus

1. Resizing the window, minimising and restoring it: anchors re-layout with no stale geometry and no swapchain or descriptor errors. Test: a resize smoke with the HUD on.
2. Clicking a button in PIE while the viewport is offset or scaled inside the editor: the hit lands on the right widget, because the cursor is mapped into the viewport image rect. Test: an injected click at the mapped position.
3. A world with zero widgets: the frame is byte-identical to today's. Test: the existing reference gates pass unchanged.
4. Holding a press on a button, then dragging off and releasing: `OnClicked` does not fire, and the game does not receive the press. Test: in U1.
5. Text with non-ASCII input, a missing font or an empty string: no crash. Missing glyphs draw as a box, and text with no font draws nothing plus one warning. Test: in U3.

## Branch and bookkeeping

- Work on `feature/game-ui`, cut from `refactor/batch2` (which is pushed and awaiting a merge decision).
- Before U1: add a `00-index.md` row quoting the user ("게임 UI도 만들자", "플레이 버튼을 누르면 빌드되게 만들기") and change spec 08's status line from "plan only" to "implementing (runtime only)".

---

### Task U0: Play (Window) builds the Game configuration first

**Model:** terra. Small editor change.

**Facts:**
- `BuildManager::Start(solution, config, target)` runs MSBuild on a worker thread.
- In a generated project the editor is `bin/<Project>-Editor.exe` and the game is `bin/<Project>-Game.exe`. They are separate outputs, so the editor can build Game while running.
- In this engine repo the editor is `bin/Test.exe`. It has no Game configuration and cannot relink itself while running.
- PIE needs no build step: BeginPlay already clears the Lua script cache, so each Play reloads scripts.

**Behaviour:**
- **Generated project** (exe stem ends in `-Editor` and `<Project>.sln` exists in the exe's parent folder):
  1. Play (Window) saves `__pie.world`.
  2. It starts `BuildManager::Start("<Project>.sln", "Game", "<Project>")` and opens the Build Log.
  3. The Play (Window) button shows "Building…" and is disabled while running.
  4. On success it launches `bin/<Project>-Game.exe --game "<world>" --rhi=<current>`. On failure it launches nothing and leaves the log open with the error.
- **Engine repo / anything else:** keep today's behaviour (launch the current exe with `--game`).
  - Log one line that the Game build step is skipped because there is no separate Game target.

**Files:** `Engine/Editor/EditorEngine.h/.cpp` (`LaunchGameProcess`, plus a pending-launch state polled each frame), `Engine/Editor/UI/FEditorPanels.cpp` (button state).

- [ ] **Step 1: Add `static FPlayTarget ResolvePlayTarget(const std::filesystem::path& editorExe)`.**
  - Return type: `struct FPlayTarget { bool buildFirst; std::string sln, project, gameExe; }`.
  - Test it in `Test/PlayTargetTest.cpp` (standalone):
    - `bin/Foo-Editor.exe` with `Foo.sln` present → buildFirst, `bin/Foo-Game.exe`;
    - `bin/Test.exe` → not buildFirst;
    - `bin/Foo-Editor.exe` without a `.sln` → not buildFirst.
- [ ] **Step 2: Implement the pending launch.** Poll `buildMgr_.Done()/Succeeded()` in the editor tick and launch once.
- [ ] **Step 3: Verify.**
  - Generate a scratch project with `Scripts/GenerateProject.ps1` under `Common/Test/`.
  - Build its Editor configuration and run it.
  - Click Play (Window). The Build Log shows the Game build, then the Game window opens.
  - Break a Game-only source and Play again: no launch, error in the log.
  - Delete the scratch project afterwards.
- [ ] **Step 4: Commit.**

### Task U1: Widget core, layout, input routing (no rendering)

**Model:** terra. Plain C++ structure and standalone tests, no GPU.

**Files:**
- Create: `Engine/UI/FWidgetApplication.h/.cpp`, `Engine/UI/UWidget.h/.cpp`, `Engine/UI/UPanelWidget.h/.cpp`, `Engine/UI/UContentWidget.h/.cpp`, `Engine/UI/UCanvasPanel.h/.cpp`, `Engine/UI/FWidgetDrawList.h`, `Engine/UI/FWidgetInput.h`
- Modify: `Engine/Input/FInputState.h/.cpp`. Expose the absolute cursor, press/release edges per button, scroll (GLFW scroll callback chained like ImGui's) and a character queue (char callback).
- Modify: `Engine/Framework/Engine.cpp:284` (hook), `Engine/Framework/FEngineLoop.cpp:48-54,79` (routing seam and Esc/Q).
- Test: `Test/WidgetCoreTest.cpp` (standalone `main`).

**Interfaces (produces):**
```cpp
struct FWidgetGeometry { glm::vec2 pos, size; };            // pixels, top-left origin
struct FAnchors { glm::vec2 min{0}, max{0}; };              // 0..1 of parent
struct FCanvasSlot { FAnchors anchors; glm::vec4 offsets; glm::vec2 alignment{0}; int zOrder=0; };
enum class EVisibility { Visible, Hidden, Collapsed, HitTestInvisible };
struct FPointerEvent { glm::vec2 pos; int button; };
// Per-frame copy of what FInputState captured, extended for UI. Built in FEngineLoop
// after FInputState::Capture; RouteInput clears consumed fields; the rest feeds world->SetInput.
struct FInputSnapshot {
  glm::vec2 cursor;                         // window pixels, top-left origin
  bool down[3], pressed[3], released[3];    // mouse L/R/M: held, edge down, edge up
  glm::vec2 scroll;
  std::vector<FKeyEvent> keyDowns, keyUps;  // edges this frame
  std::vector<unsigned> chars;              // codepoints from the GLFW char callback
  FInputState world;                        // what the game sees; cleared fields stay cleared
};
struct FKeyEvent { int key; int mods; };

class UWidget {
public:
  virtual ~UWidget();
  virtual void Tick(float dt) {}
  virtual void Paint(FWidgetDrawList& out) const {}
  virtual glm::vec2 DesiredSize() const { return {0,0}; }
  virtual bool OnMouseDown(const FPointerEvent&) { return false; }
  virtual bool OnMouseUp(const FPointerEvent&) { return false; }
  virtual bool OnMouseMove(const FPointerEvent&) { return false; }
  virtual void OnMouseEnter() {} virtual void OnMouseLeave() {}
  virtual bool OnKeyDown(const FKeyEvent&) { return false; }
  virtual bool OnKeyUp(const FKeyEvent&) { return false; }
  virtual bool OnChar(unsigned codepoint) { return false; }
  virtual bool IsFocusable() const { return false; }
  const FWidgetGeometry& Geometry() const; EVisibility visibility = EVisibility::Visible;
  UWidget* Parent() const;
};

class FWidgetApplication {
public:
  void SetViewportRect(glm::vec2 origin, glm::vec2 size);   // PIE maps into the image rect
  void AddToViewport(std::shared_ptr<UWidget> root, int zOrder = 0);
  void RemoveFromViewport(UWidget*);
  void Tick();                                              // own clock
  // Consumes handled input; returns what the game should still see.
  FInputSnapshot RouteInput(const FInputSnapshot& raw);
  std::shared_ptr<const FWidgetDrawList> TakeDrawList();
  bool HasVisibleWidgets() const;
  UWidget* FocusedWidget() const; void SetFocus(UWidget*);
  void SetTimeSourceForTest(std::function<double()>);
};

struct FWidgetDrawElement {           // one quad
  glm::vec2 pos, size; glm::vec4 color; glm::vec4 radii; float borderWidth;
  enum Kind : uint8_t { Rect, Circle, Ring, Image, Glyph } kind;
  uint32_t texture; glm::vec4 uv; float ringInner, ringFill;   // ringFill: 0..1 arc for radial gauge
  glm::vec4 clip;                                              // scissor rect
};
struct FWidgetDrawList { std::vector<FWidgetDrawElement> elements; glm::vec2 viewportSize; };
```

- [ ] **Step 1: Write the failing tests** in `Test/WidgetCoreTest.cpp`:
  - `Anchors_StretchAndCorner`: a 1280×720 root. A child with anchors (1,0)-(1,0), offsets (-210,10,200,40) and alignment (0,0) gets pos (1070,10) and size (200,40). After resizing to 1920×1080, its pos is (1710,10).
  - `HitTest_TopZWins`: two overlapping children with z 0 and 1. A click at the overlap goes to z 1.
  - `Bubbling_StopsAtHandled`: leaf unhandled, parent handled, root not called. Record the order.
  - `Click_PressAndReleaseSameWidget`: press on A, release on B → no click. Press and release on A → one click. (Use a test widget; `UButton` comes in U3.)
  - `Input_HandledNotForwarded`: a press over a handling widget is cleared from the returned snapshot. A press over empty space passes through.
  - `Focus_KeysGoToFocused`: click a focusable widget, send a key. Only that widget's path gets it.
  - `Clock_IgnoresWorldPause`: inject a time source that steps 1/60. Tick deltas are 1/60, and a 5 s jump is clamped to 0.1.
  - `Collapsed_NotHitNorPainted`, `HitTestInvisible_PaintedNotHit`.
  - `QuitKey_ConsumedByFocusedWidget`: a focused widget that handles 'Q' and Esc means `RouteInput` clears them from `world`, so the Game-role quit check (moved after routing) does not fire. With no focus, Q still quits.
- [ ] **Step 2:** Run `powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1`. Expected: WidgetCoreTest fails to compile or fails.
- [ ] **Step 3: Implement the core.**
  - Layout is a top-down pass with the canvas slot math above.
  - The hit test walks children in reverse z order.
  - Store the hover path to emit Enter and Leave.
- [ ] **Step 4: Wire the engine.**
  - `Engine` owns one `FWidgetApplication`. Expose it with `Engine::WidgetApp()`.
  - Call `Tick()` between `Engine.cpp:284` and `:285`, and at the GL equivalent `:291-292`. Gate PIE on `playing_`.
  - In `FEngineLoop` before `world->SetInput`, call `RouteInput`.
  - The Esc/Q quit happens only if the UI did not handle the key.
  - In the editor, PIE sets the viewport rect from `EditorEngine::DrawViewport` (EditorEngine.cpp:1641).
- [ ] **Step 5:** Run the standalone tests and expect all of them to pass. Then build Debug Win32 and run packaging. Expect a clean build: no widgets yet, so there is no visual change.
- [ ] **Step 6: Commit.**

### Task U2: SDF UI renderer, text and images (Vulkan, GL string)

**Model:** Astra. Shader, pipeline and render-thread work.

**Files:**
- Create: `Shaders/Vulkan/WidgetSDF.vert.glsl`, `Shaders/Vulkan/WidgetSDF.frag.glsl`, plus a manifest entry.
- Create: `Engine/UI/FWidgetRenderer.h/.cpp`, `Engine/UI/FWidgetFontAtlas.h/.cpp` (with `STB_TRUETYPE_IMPLEMENTATION` in its own TU from `imstb_truetype.h`), `Engine/UI/FWidgetTextureCache.h/.cpp` (stb_image).
- Modify: `Engine/Render/Shaders/FShaderType.h/.cpp` (`FWidgetSDFShader`, `IMPLEMENT_GLOBAL_SHADER`, GLSL 330 string), `Engine/Framework/FEngineLoop.cpp:80-81` (game swapchain pass), `Engine/Render/FSceneRenderer.cpp:851` (PIE pass after `AddPostProcessingPasses` writing `output`).
- Test: `Test/WidgetRendererTest.cpp` (standalone: batching and font atlas on the CPU), a `--vk-game-ui-smoke` mode in `Test/main.cpp` next to `:11004`, and a block in `Test/RunVulkanSmoke.ps1` after `:237`.

**Interfaces:**
- Consumes `FWidgetDrawList` from U1.
- Produces:
```cpp
class FWidgetRenderer {
public:
  void Render(FRHICommandList&, const FWidgetDrawList&, FRHITexture* target);  // Load/Store pass
  struct FStats { uint32_t elements, drawCalls, batches; } LastStats() const;
};
struct FGlyph { glm::vec2 size, bearing; float advance; glm::vec4 uv; };
class FWidgetFontAtlas { public:
  // Fonts tried in order per codepoint. v1 ships Inter only (Latin); a Hangul-capable
  // font added to the list later works without code changes.
  bool AddFont(const std::string& ttfPath);
  void SetPixelSize(float px);
  const FGlyph* Find(unsigned codepoint);   // rasterises on first use into a 1024x1024 R8 page;
                                            // nullptr if no font has it -> caller draws box glyph
  FRHITexture* Texture() const;             // re-uploaded only when a new glyph was added
  bool Dirty() const; };
uint32_t FWidgetTextureCache::Acquire(const std::string& contentPath);  // 0 = missing
```

Shader contract:
- **Vertex shader:** expands per-element data into a quad. Instanced, or 4 vertices per element: pick one and record it.
- **Fragment shader:**
  - Rounded box distance (spec 08: Slate `GetRoundedBoxDistance`).
  - Circle: `length(p) - r`.
  - Ring: `abs(length(p) - (rOuter+rInner)/2) - (rOuter-rInner)/2`, with an arc mask from `ringFill` for the radial gauge.
  - Border: `abs(d) - borderWidth/2`.
  - Coverage: `smoothstep(0.5, -0.5, d)` (one pixel).
  - Image and glyph sample the bound texture: glyph alpha, image RGBA.
- **Output:** premultiplied alpha, blended over the target.

Font location:
- At runtime the font is `Content/Engine/Fonts/Inter-Regular.ttf`. Copy it there from `Engine/Editor/External/fonts/` together with its OFL license file.
- The lookup is the content directory first, then the engine root. It is `GAME_BUILD`-safe and does not use `FUIApplication`.
- `Template/Package.ps1` copies that folder.
- `Test/ScriptPackagingTest.ps1` asserts the font and license are in the package.

- [ ] **Step 1: Write the failing tests.**
  - `Batch_SameTextureMerges`: 100 rects followed by 50 glyphs give 2 draw calls. Interleaving glyph, rect, glyph gives 3, because order is preserved.
  - `FontAtlas_LoadsInter`: glyph 'A' exists with non-zero advance. Codepoint 0x4E00 gives nullptr, and no crash.
  - `Texture_MissingReturnsZero`.
- [ ] **Step 2:** Run the standalone tests. Expect failures.
- [ ] **Step 3: Implement the shader, renderer, atlas and texture cache.**
  - The draw list goes to the render thread as `shared_ptr<const FWidgetDrawList>`, submitted after `DrawScene` and before `VulkanPresent`.
  - Model it on `FUIApplication.cpp:129-133`.
  - Record with the `FImGuiVulkanRenderer::RenderToTarget` pattern: a Load/Store pass on the target, then `InvalidateCachedCommandState()`.
- [ ] **Step 4: Gate.** `--vk-game-ui-smoke` installs a demo HUD on `FVulkanGameSmokeApp`:
  - a rounded panel at the top-left;
  - a circle and a ring gauge at 0.65;
  - the text "HP 75";
  - an image (any Content texture).
  It captures frame 119. `RunVulkanSmoke.ps1` probes pixels:
  - inside the panel equals the panel colour ±2;
  - outside is the scene;
  - the ring arc pixels at 0.6 vs 0.7 of the arc differ (filled vs empty);
  - at the circle edge there is at least one pixel with partial coverage (between the two colours), which proves antialiasing;
  - Vulkan validation errors = 0;
  - the stat `drawCalls` is less than or equal to the number of textures plus 1.
- [ ] **Step 5: Run the gates.**
  - Build, standalone, packaging, README GL gates.
  - RunVulkanSmoke on NVIDIA and AMD.
  - All existing references are byte-identical, because no widgets means no UI pass.
  - Capture the demo HUD PNG for the conductor to view.
- [ ] **Step 6:** Decide GL support and note it in spec 08. Commit.

### Task U3: Widgets, focus, demo HUD, PIE integration

**Model:** terra. Widget classes on a settled core and renderer.

**Files:**
- Create in `Engine/UI/`:
  - stage 1: `UImage`, `UTextBlock`, `UButton`, `UProgressBar` (bar and radial), `USlider`;
  - stage 2: `UVerticalBox`, `UHorizontalBox`, `UOverlay`, `UBorder`, `UScrollBar`, `UCheckBox`, `UEditableText`, `UUserWidget` (`.h/.cpp` each).
- Create: `Engine/UI/FDemoHUD.h/.cpp`, a C++ demo with a health bar, a button, a slider and a radial gauge. Show it in game mode with `--demo-hud` and in PIE from an editor toggle under Window → "Demo HUD (PIE)".
- Test: extend `Test/WidgetCoreTest.cpp`, and add `--vk-editor-pie-ui-smoke` in `Test/main.cpp` plus a block in `RunVulkanSmoke.ps1`.

**Interfaces:**
- Consumes U1 and U2.
- Each widget exposes plain C++ properties (`text`, `color`, `percent`, `value`, `isChecked`) and C++ delegates (`std::function`):
  - `UButton::OnClicked`
  - `USlider::OnValueChanged(float)`
  - `UCheckBox::OnCheckStateChanged(bool)`
  - `UEditableText::OnTextCommitted(std::string)`
- `UUserWidget` owns a root widget and has `Construct()`/`Tick(dt)` overrides. It is the future Lua attach point, but has no Lua yet.

- [ ] **Step 1: Write the failing tests.**
  - `Button_Click`: press and release inside → OnClicked once. Release outside → none. The press is not forwarded to the game.
  - `Slider_DragClamps`: dragging past the end gives a value of 1.0. OnValueChanged fires on change only.
  - `VerticalBox_Stacks`: three children with heights 20, 30 and 40 and padding 4 give y = 0, 24, 58.
  - `EditableText_FocusAndChars`: click to focus, type "hé", Backspace, Enter → committed "h".
  - `CheckBox_Toggles`.
  - `ScrollBar_ClampsThumb`.
  - `TextBlock_EmptyAndMissingFont`: no crash. A missing font gives one warning.
  - `ProgressBar_RadialFill`: 0.65 emits a ring element with `ringFill` 0.65.
- [ ] **Step 2:** Run the tests. Expect failures.
- [ ] **Step 3: Implement the widgets and the demo HUD.**
- [ ] **Step 4: PIE gate.** `--vk-editor-pie-ui-smoke`:
  - Start PIE with the demo HUD, with the editor viewport not at the window origin.
  - Inject a click at the button's mapped screen position. Assert OnClicked fired and the world did not receive the press.
  - Resize the window and assert the anchored health bar keeps its right margin.
  - Capture.
- [ ] **Step 5: Run all gates.**
  - Run the U2 gates.
  - Also run the Game-configuration gate:
    - generate a scratch project under `Common/Test/`;
    - build its Editor and Game configurations (both must compile with `GAME_BUILD`);
    - run `<Project>-Game.exe --game <world> --demo-hud --capture=<png>`;
    - run `Template/Package.ps1` on it and launch the packaged game with `--demo-hud`. The font must load and the text must be visible.
  - Capture game-mode, packaged and PIE PNGs.
  - Delete the scratch project.
- [ ] **Step 6: Update the docs and commit.**
  - Docs: README usage (`--demo-hud`, PIE toggle), spec 08 status lines, and the repo CLAUDE.md sentence "the game UI described in 08 is not implemented". Each doc change goes through the conductor for the CLAUDE.md approval rule.

---

## Model assignment and resources

| Task | Model | Why |
|---|---|---|
| U0 | terra | Small editor change on the existing BuildManager |
| U1 | terra | C++ structure plus standalone tests; low GPU risk |
| U2 | Astra | Shader, pipeline and render-thread submission (user ruling: Astra for shader/GPU) |
| U3 | terra | Widget classes and gates on top of a fixed core |
| Review | Claude opus subagent | Formal review per bundle |
| Recheck | opus plus terra | Different provider |

- **Order:** U0 → U1 → U2 → U3, serial. Each task builds on the previous interfaces. Only one writer at a time.
- **Bundles:** A = U0 + U1, B = U2, C = U3.
- **Locks:**
  - `build:MyFirstGameEngineProject` for every build and gate.
  - `computer-use` only for the final hands-on look in the editor (SendInput, PID-checked).

## Hands-on check (after C)

In the editor, start PIE with the demo HUD:
- click the button;
- drag the slider;
- type in the text box;
- resize the window.

Then run `--game` with `--demo-hud`. The conductor views the captures.
