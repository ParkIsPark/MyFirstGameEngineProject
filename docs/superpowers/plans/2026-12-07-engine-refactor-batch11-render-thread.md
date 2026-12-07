# Batch 11 — R7.5 (1) Render Thread Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** One game thread + one render thread. The game thread computes frame N+1 while the render thread draws frame N, and a single fence keeps the render thread at most one frame behind (`FFrameEndSync`). An option turns the thread off, so the same command queue runs inline.

**Architecture:**
- `EnqueueRenderCommand` keeps its signature (R5 decision: callers do not change). Behind it is a real command queue that a render thread drains.
- The frame render becomes one `"DrawScene"` command carrying a by-value frame package that the game thread builds.
- FScene, proxies, draw commands and every GL call belong to the render thread.
- Bundle M lands all of this with the thread **off**, with zero behaviour change.
- Bundle N moves the GL context to the render thread and turns the thread on.

**Tech Stack:** C++17 `std::thread`, `std::mutex`, `std::condition_variable`; GLFW/WGL context handoff; Dear ImGui draw-data copy.

**Spec:**
- `docs/superpowers/specs/engine-refactor/03-scene-renderer-threads.md`: the R7.5 row (1); the sections "렌더 명령 인터페이스를 R5에 먼저 도입", "프리미티브 추가·갱신 경로" and "R7.5 (1) 렌더 스레드 수명".
- Decisions are recorded in `00-index.md` (2026-12-02, 2026-12-03, 2026-12-04).

**Out of scope:**
- R7.5 (4) tick parallelization gets its own later plan (batch 12).
- R7.5 (2), the general task system, comes after Vulkan, as the spec says.
- R7.5 (3), parallel command buffer recording, also comes after Vulkan, as the spec says.

## Global Constraints

- `EnqueueRenderCommand(const char* name, F&& cmd)`:
  - The call-site signature does not change.
  - Lambdas capture by value: proxy pointers and matrix copies. They never capture game-thread objects by reference.
  - A graph pass already runs on the render thread and never re-enqueues.
- The option is the CVar `r.RenderThread` (int 0/1), also read from the project `[Render] RenderThread=` key.
  - Bundle M default: 0.
  - The Bundle N default is decided at the end of N, from evidence. See Ruling 4.
- Option off:
  - The command runs immediately on the calling thread.
  - `FlushRenderingCommands()` is a no-op.
  - Behaviour is byte-identical to the base commit.
- Render thread creation and shutdown:
  - Created after GL/RHI init and before world load.
  - Shutdown order: `FlushRenderingCommands()` → join → RHI/GL shutdown.
- `FlushRenderingCommands()` call sites:
  - window resize
  - PIE start and stop
  - `SetEditorWorld`
  - shader reload
  - shared-asset mutation (Ruling 2)
  - shutdown
- Deletion: proxies and GPU resources are deleted through render commands. This covers component destroy, mesh replace and material replace.
- RT off must never initialize, allocate, upload, draw, dispatch or synchronize a ray backend (CLAUDE.md). The rule holds with the thread on as well.
- Lua VM, `UWorld` tick and ImGui frame construction (`NewFrame` … `ImGui::Render`) stay on the game thread. Only `ImGui_ImplOpenGL3_RenderDrawData` of a deep copy runs on the render thread.
- New headers and sources are registered in all six project/filter files.
- Existing `Test.exe` selftests and standalone tests run with the thread off. Bundle N adds explicit thread-on gates.
- Serial MSBuild with `_CL_=/FS`. Bus locks: `build:myfirstgameengineproject`, `screen`, `file:myfirstgameengineproject-vcxproj`.

## Rulings (recorded here, user informed in the batch report)

1. **The frame package is by value; assets are long-lived references.**
   - The game thread builds `FSceneRenderFrame` by value. It holds:
     - view: camera matrices, viewport size, show flags, `hiddenActors` as an id set
     - resolved `FRenderFeatures` and the shading model
     - render quality
     - light snapshots
     - environment/HDRI parameters
     - the target handle
   - Proxies keep `const UMesh*` and `const Material*` asset references, as the R5 and R7 decisions already do. Assets outlive any frame in flight.
   - `FMeshSceneProxy::Owner` becomes a value id (`uintptr_t` or the actor id), used only for `hiddenActors` membership. It is never dereferenced.
2. **Shared-asset mutation flushes first** (the UE `PreEditChange` → `FlushRenderingCommands` pattern).
   - These calls `FlushRenderingCommands()` before mutating CPU data the render thread may read:
     - `UMesh` geometry edits: `MarkGeometryDirty`, `FinalizeGeometry` and shape-parameter regeneration
     - shared `UMaterial`/`Material` live edits
     - texture/HDRI reload
   - These are editor-time actions, so a flush per edit is acceptable.
   - Per-component override material values travel by value in the proxy snapshot, which is recreated through `MarkRenderStateDirty`.
3. **Stats are read through a snapshot.**
   - The render thread publishes `FWorldRendererStats` into a mutex-protected copy at the end of each DrawScene.
   - `FSceneRenderer::Stats()` returns that copy by value or by const ref to it. UI reads are therefore one frame old with the thread on, which is acceptable.
4. **Default on or off:** Bundle M lands with off. At the end of Bundle N, the controller flips the default to on only if every thread-on gate passes and the controller has viewed thread-on screenshots. Otherwise the default stays off and the reason is recorded.
5. **K advisory 1 lands here:** draw-command baking moves into the `AddPrimitive` render command (spec "R7 draw 명령 캐시": bake at scene add). Lazy baking in the pass is removed.

## Review Focus

1. Destroying an Actor while its frame is in flight. Expected: the render thread never draws or dereferences a deleted proxy or component. Pinned in Task 1 (deferred delete) and in the Task 3 thread-on PIE/destroy loop.
2. Repeated window resize, PIE start/stop and world switch with the thread on. Expected: no crash, no GL error, and no stale target size. Pinned in the Task 3 gate.
3. Shutdown with commands still queued. Expected: flush, join, then GL release, with no leaked thread and no leaked GL names, in both modes. Pinned in Task 3.
4. Editing shared material or mesh shape parameters in Details while the thread is on. Expected: no torn reads and the edit shows next frame. Pinned in Task 2 (flush points) and Task 3 (gate).
5. Thread off. Expected: every existing gate gives an identical result and the frame counters are unchanged. Pinned in Tasks 1 and 2.

---

## Bundle M — infrastructure, thread off (Tasks 1 ∥ 2, one review)

Tasks 1 and 2 run in parallel. Their file sets are disjoint, as listed below. Task 2 codes against the Task 1 interfaces written here; the controller merges and builds once.

### Task 1 (W-R): render command queue, DrawScene split, render-side ownership

**Files:**
- Create: `Engine/Render/RenderingThread.h`, `Engine/Render/RenderingThread.cpp`
- Modify: `Engine/Render/RenderCommand.h`
- Modify: `Engine/Render/FSceneRenderer.h/.cpp`
- Modify: `Engine/Render/FScene.h/.cpp`
- Modify: `Engine/Render/FPrimitiveSceneProxy.h/.cpp`
- Modify: `Engine/Render/FRenderScene.h/.cpp`
- Modify: GPU-resource owners that must delete through commands (`UGPUMeshCache` and the texture caches in `Engine/Render/**`)
- Modify: `Engine/Developer/FDeveloperWorldRenderRoute.cpp` (adapt to the split)
- Modify: the six project/filter files (vcxproj lock)
- Test: the `Test/main.cpp` render selftests, under the existing flags only. `Test/main.cpp` is Task 1-only in this bundle.

**Interfaces (produces; Task 2 codes against these exactly):**
- `enum class ERenderThreadMode { Off, On };`
- `void StartRenderingThread(ERenderThreadMode mode, std::function<void()> makeContextCurrentOnRenderThread);`
  - Bundle M is called with Off.
  - In Bundle N, On hands the context over through the callback.
- `void StopRenderingThread();` flushes, joins, and leaves the context current on the caller.
- `bool IsRenderingThreadRunning();`
- `bool IsInGameThread();` and `bool IsInRenderingThread();`
  - With the mode Off, the game thread counts as both.
- `void FlushRenderingCommands();`
- `class FFrameEndSync { public: void Sync(); };`
  - Called once per frame at the end of the game frame.
  - It inserts a fence command and waits for the *previous* frame's fence, so the render thread is at most one frame behind.
  - A no-op when Off.
- `template<class F> void EnqueueRenderCommand(const char* name, F&& cmd);`
  - Unchanged signature.
  - Off: runs inline.
  - On: pushes `std::function<void()>` with the name to the queue.
- `struct FSceneRenderFrame`: the by-value package from Ruling 1, including the target pointer and the developer route selection.
- `FSceneRenderFrame FSceneRenderer::BuildFrame(const UWorld& world, const ACamera& camera, const FSceneRenderFrameInputs& inputs);`
  - Runs on the game thread and only reads the world.
  - `FSceneRenderFrameInputs` holds what `Render(...)` takes today besides world and camera.
- `void FSceneRenderer::RenderFrame_RenderThread(FScene* scene, const FSceneRenderFrame& frame);`
  - Runs on the render thread.
  - Falls back to immediate extraction for worlds without an FScene, as today.
- The existing `bool FSceneRenderer::Render(UWorld&, ...)` stays as a wrapper: `BuildFrame` plus `EnqueueRenderCommand("DrawScene", …)`. Off is therefore identical, and tests and the deprecated callers still compile.
- `FWorldRendererStats FSceneRenderer::Stats() const;` returns the published snapshot (Ruling 3).

- [ ] Step 1: Implement `RenderingThread.*` and the new `RenderCommand.h`.
  - Off mode is inline.
  - On mode uses a queue with one worker thread, `FlushRenderingCommands` as an enqueue-and-wait marker, and `FFrameEndSync` as two-slot fences.
  - Debug `assert(IsInRenderingThread())` goes in `FScene` command bodies and RHI device entry points.
  - Debug `assert(IsInGameThread())` goes in `FScene::AddPrimitive`, `RemovePrimitive`, `UpdatePrimitiveTransform` and `RecreatePrimitive`, at the game-side part before the enqueue.
- [ ] Step 2: Split `FSceneRenderer` into `BuildFrame` and `RenderFrame_RenderThread`.
  - Move every `UWorld` read into `BuildFrame`: lights, environment, camera, scene overrides, hidden actors.
  - Keep `Render` as the wrapper.
  - The stats snapshot is published at the end of `RenderFrame_RenderThread`.
- [ ] Step 3: Proxy and scene changes.
  - `Owner` becomes a value id (Ruling 1).
  - Draw-command baking moves into the AddPrimitive and Recreate render commands (Ruling 5).
  - Proxy deletion stays inside the RemovePrimitive command.
  - GPU mesh and texture resource release goes through `EnqueueRenderCommand("Release…")`.
- [ ] Step 4: Build, then verify with the thread Off (`r.RenderThread 0`):
  - standalone suite
  - ScriptPackagingTest
  - GL gates: lifecycle 18/18, routing 16/16, raster-lighting 81/81, performance 395/395, plus the batch 9/10 instancing and override gates
  - Expected: identical counts and identical `drawCommandRebuilds`, `instanceBufferUploads` and `hardwareDrawCalls`.
- [ ] Step 5: Write `task-1-report.md` (no commit).

### Task 2 (W-U): game-side wiring, option, flush points, UI stats reads

**Files:**
- Modify: `Engine/Framework/FEngineLoop.cpp/.h`
- Modify: `Engine/Framework/Engine.cpp/.h`
- Modify: `Engine/Framework/GameEngine.cpp/.h`
- Modify: `Engine/Editor/EditorEngine.cpp/.h`
- Modify: `Engine/Editor/UI/**`
- Modify: `Engine/Editor/FUIApplication.cpp/.h`
- Modify: `Engine/Mesh/UMesh.cpp` (flush in the geometry mutators)
- Modify: material and texture reload sites outside `Engine/Render/**`
- Modify: `Engine/Render/FRenderQualityCVars.cpp` (register `r.RenderThread`)
- Test: `Test/ScriptEditorWorkflowTest.cpp` or the existing editor workflow test, only if an existing assertion breaks.

**Interfaces (consumes):** everything in the Task 1 block, verbatim.

- [ ] Step 1: Register `r.RenderThread` (default 0) and read `[Render] RenderThread`.
  - `Engine::Init` calls `StartRenderingThread(mode, …)` after GL/RHI init and before world load.
  - `Engine` shutdown calls `StopRenderingThread()` before RHI/GL release and before `glfwDestroyWindow`.
  - Bundle M passes Off whatever the CVar says. A one-line TODO notes that Bundle N enables On.
- [ ] Step 2: Add `FFrameEndSync::Sync()` at the end of `FEngineLoop::Tick`, after `engine_->Tick(dt)` and `ui->EndFrame()`.
  - Add `FlushRenderingCommands()` at window resize (`Engine::handleResize` before `glViewport`), `OnPlay`, `OnStop`, `SetEditorWorld`, and wherever shaders are reloaded.
- [ ] Step 3: Add shared-asset flush points (Ruling 2):
  - the `UMesh` geometry mutators
  - the shape-parameter regeneration path
  - shared material live edits in the Details panel (the sites at `EditorEngine.cpp` around the material panel and `FEditorPanels.cpp`)
  - texture/HDRI reload
- [ ] Step 4: Change UI reads of `worldRenderer_.Stats()` to take one snapshot per UI frame: `const auto stats = worldRenderer_.Stats();`. No other behaviour change.
- [ ] Step 5: Build, then verify with the thread Off:
  - the editor and game boot selftests
  - ScriptEditorWorkflowTest
  - one editor screenshot after merge, done by the controller
- [ ] Step 6: Write `task-2-report.md` (no commit).

**Bundle M review:** one Neon formal review of the merged M diff, then fixes, then a recheck (Neon resolution and Sol regression), then a commit.

---

## Bundle N — thread on (Task 3, single worker, one review)

### Task 3 (W-R): context handoff, ImGui copy, thread-on gates

**Files:**
- `Engine/Render/RenderingThread.*`
- `Engine/Framework/Engine.cpp`
- `Engine/Framework/FEngineLoop.cpp`
- `Engine/Editor/FUIApplication.*`
- `Engine/Editor/EditorEngine.cpp` (the Render ordering only)
- `Test/main.cpp` (new `--render-thread-selftest`)

W-U is idle or on other work and touches none of these.

- [ ] Step 1: Context handoff.
  - The game thread calls `glfwMakeContextCurrent(nullptr)`.
  - The render thread makes the window context current in the start callback.
  - `glfwSwapBuffers` moves into a `"Present"` render command enqueued after DrawScene and UI.
  - `glfwPollEvents`, input capture and the resize callback stay on the game thread.
  - `glClear` and `glViewport` move into commands.
- [ ] Step 2: ImGui.
  - `ImGui_ImplOpenGL3_NewFrame` device-object creation runs once on the render thread through a flush-at-init command.
  - Each frame, the game thread runs `NewFrame` … `ImGui::Render()`, then deep-copies `ImDrawData` (cmd lists, vtx/idx buffers, display pos/size, framebuffer scale) into a value that is enqueued as `"DrawUI"`. The render thread calls `ImGui_ImplOpenGL3_RenderDrawData` on the copy.
  - `ImGui::Image` texture ids are GL names owned by render-thread targets. The ids are plain integers and stay valid because targets are deleted only through commands after a flush.
- [ ] Step 3: Enable `r.RenderThread 1` support end to end.
  - Overlap stats: `gameThreadMs`, `renderThreadMs`, `overlapMs` per frame, plus cumulative `renderThreadFrames`, published with the stats snapshot.
- [ ] Step 4: `--render-thread-selftest` (thread on). It checks four things:
  - (a) 300 frames of the default world with resize every 30 frames.
  - (b) 10 PIE start/stop cycles with an actor spawn and destroy each cycle.
  - (c) A shared material edit and a cube half-extent edit during the run.
  - (d) Shutdown with commands still queued.
  - Assertions:
    - no GL error at each Present
    - `rayResourceAllocations == rayReleasedResources` and live GL name counts back to baseline after shutdown
    - `renderThreadFrames` ≥ 300
    - `overlapMs` > 0 in at least half the frames
    - the deleted proxy count matches the removes
  - The same run with the thread off gives identical frame-content checks.
- [ ] Step 5: Visual evidence. Capture editor and game screenshots in both modes, with RT off and RT on (Compatible). The worker views them and the controller views them.
- [ ] Step 6: Update CLAUDE.md "Normal rendering contract" with the thread model, and update the rendering guide's code map.
- [ ] Step 7: Write `task-3-report.md` (no commit). The controller applies Ruling 4.

**Bundle N review:** Neon formal review, fixes, recheck, commit. The PR is not part of this plan; push and PR only on user request.
