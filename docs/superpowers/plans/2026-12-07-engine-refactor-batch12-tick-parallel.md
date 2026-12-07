# Batch 12 — R7.5 (4) Tick Parallelization Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Put R3's `FTickTaskManager` on top of a small task graph.
- Stage 1 routes every tick through the game-thread queue and checks the graph structure: prerequisites, group demotion and cycle detection.
- Stage 2 moves `bRunOnAnyThread` ticks and the physics step to worker threads.

**Architecture:**
- `FTask` carries an atomic prerequisite counter, a list of subsequents, and the thread it runs on.
- `FTaskGraph` owns the worker threads, a shared worker queue and a game-thread queue.
- `FTickTaskManager::StartFrame` builds the per-frame graph with a `QueueTickFunction`-style DFS.
- `RunTickGroup` enqueues the ready tasks and makes the game thread drain its own queue until the group completes.
- Physics splits into two tick functions. `FStartPhysicsTickFunction` launches the solver step as a worker task; the new `FEndPhysicsTickFunction` waits for it and applies the results through setters on the game thread.

**Tech Stack:** C++17 `std::thread`, `std::atomic`, `std::mutex`, `std::condition_variable`. The base is `Engine/Threading/ThreadPool.h`.

**Spec:** `docs/superpowers/specs/engine-refactor/03-scene-renderer-threads.md`
- Section "R7.5 (4) 틱 병렬화": new objects, `FTickFunction` additions, `FTickTaskManager`, safeguards, rollout order.
- Recorded in `00-index.md` (2026-12-03, user "ㅇㅇ 넘겨"; the rollout order was set by the user).

**Out of scope:**
- R7.5 (2), the general task system for culling and collision fan-out, comes after Vulkan.
- These are deferred by the spec: `ShouldConsiderPrerequisite`, `EndTickGroup` extension, `QueueTickFunctionParallel`, high-priority ticks.
- `SendAllEndOfFrameUpdates` stays single-phase. The spec's "split into start and finish" idea is reviewed in the report only.

## Global Constraints

- **Rollout order (user):**
  - Stage 1: all ticks run on the game-thread queue. The results must equal R3 sequential execution.
  - Stage 2: only `bRunOnAnyThread` ticks and physics go to workers.
- **Thread rules:**
  - Lua VM, script ticks, ImGui and any `UWorld`/Actor mutation stay on the game thread.
  - A `bRunOnAnyThread` tick computes only from its own data. Its result is applied by a game-thread tick ordered after it through a prerequisite.
- **Debug asserts:** `assert(IsInGameThread())` goes in:
  - `USceneComponent` transform setters
  - `MarkRenderStateDirty` and `MarkRenderTransformDirty`
  - end-of-frame list registration (`componentsNeedingEndOfFrameUpdate_`)
  - `FTickFunction` register, unregister and enable
- **`IsInGameThread()` is reused, not redefined:** it is the existing function in `Engine/Render/RenderingThread.h` (batch 11). It compares against the stored game thread id and returns false on worker threads.
- **Actual tick group:** max(each prerequisite's actual group, the desired group, the current group). A tick demoted into TG_StartPhysics or TG_EndPhysics moves to the next normal group (`CanDemoteIntoTickGroup`) and logs one debug line.
- **Cycles:**
  - A cycle is detected with visited and queued marks per frame. The back edge is dropped with one warning per edge per frame, and the frame continues.
  - Destroyed prerequisites are removed from the list. Disabled prerequisites are ignored.
- **Prerequisite references:** these are weak references. They are stored as `FTickFunction*`, and unregistering a tick function erases it from every list that holds it, so no list ever keeps a dangling pointer.
- **Worker count:** `max(1, hardware_concurrency - 2)`, leaving cores for the game and render threads. The CVar `t.TaskWorkers` overrides it (0 = auto).
- **Determinism:** in stage 2, physics results must be identical to stage 1 for the same inputs. The solver reads and writes only its own body state during the step.
- New headers and sources are registered in all six project/filter files.
- Do not touch `Engine/Render/**`, `Engine/Framework/**` or `Engine/Editor/**`. Batch 11 Task 3 owns those during this batch. `RenderingThread.h` is read only.
- Serial MSBuild with `_CL_=/FS`. Bus locks: `build:myfirstgameengineproject`, `file:myfirstgameengineproject-vcxproj`.

## Rulings

1. **Physics split.** `UPhysicsWorld::Tick` currently integrates and resolves collisions on the components themselves.
   - Stage 2 splits it into:
     - `GatherBodies()` on the game thread: copies a value array of body state.
     - `Step(bodies, dt)` on a worker: pure, touches no `UObject`.
     - `ApplyResults(bodies)` on the game thread, in `FEndPhysicsTickFunction`: setters plus the `isGrounded`/velocity write-back.
   - Gather runs in `FStartPhysicsTickFunction`, which then launches Step and returns.
   - In stage 1, the same three calls run back to back on the game thread, all inside `FStartPhysicsTickFunction`. `FEndPhysicsTickFunction` only marks completion. Applying at End in stage 1 would let stale physics values overwrite DuringPhysics edits and break "stage 1 equals R3" (amended 2026-12-07 after a worker question).
   - In stage 2, Apply moves to `FEndPhysicsTickFunction`. While a step is in flight, physics owns the transforms of simulating bodies, as in UE. A DuringPhysics tick that moves a simulating body is overwritten at End. This behaviour difference is documented, not hidden.
2. **Physics position in the frame.** End physics is a real tick function in TG_EndPhysics. TG_DuringPhysics game-thread ticks run while the solver works, and that is the overlap the spec asks us to measure.
3. **Script ticks.** Lua and script component ticks always run on the game thread. `bRunOnAnyThread` is forced off for them; the force-off is asserted in debug builds.

## Review Focus

1. A prerequisite is destroyed mid-frame, for example an Actor destroyed by a tick earlier in the same group. Expected: no crash, and the dependent still ticks once. Pinned in Task 1.
2. A cycle between two Actors' ticks. Expected: one warning, both tick once, and no hang. Pinned in Task 1.
3. A tick whose prerequisite is in a later group. Expected: it is demoted to that group, and from Start/EndPhysics to the next normal group. Pinned in Task 1.
4. Pause, TickInterval and Time Dilation with prerequisites. Expected: the same behaviour as R3 (skipped ticks do not block dependents, and the accumulated time is preserved). Pinned in Task 1.
5. A worker tick calling a setter. Expected: a debug assert fires, and release builds behave unchanged. Physics results are bitwise equal between stages. Pinned in Task 2.

---

## Bundle O — stage 1, game-thread graph (Task 1, W-U)

### Task 1: FTask/FTaskGraph, prerequisites, DFS StartFrame, physics split run inline

**Files:**
- Create: `Engine/Threading/FTaskGraph.h`, `Engine/Threading/FTaskGraph.cpp`
- Modify: `Engine/World/TickFunction.h/.cpp`
- Modify: `Engine/World/FTickTaskManager.h/.cpp`
- Modify: `Engine/World/UWorld.h/.cpp`
- Modify: `Engine/World/USceneComponent.cpp` and `Engine/World/UActorComponent.cpp` (asserts only)
- Modify: `Engine/Physics/UPhysicsWorld.h/.cpp` (Gather/Step/Apply split, Ruling 1)
- Modify: the six project/filter files
- Test: extend the existing standalone tick test, if there is one, by finding the R3 tick test under `Test/` (for example `Test/TickTaskManagerTest.cpp`). Otherwise add one standalone source `Test/TickGraphTest.cpp` with its own `main()`, outside Test.vcxproj, run by `RunStandaloneTests.ps1`.

**Interfaces (produces):**
- `enum class ENamedThread { GameThread, AnyThread };`
- `class FTask`:
  - `std::function<void()> Work`
  - `ENamedThread Thread`
  - `std::atomic<int> RemainingPrereqs`
  - `std::vector<FTask*> Subsequents`
  - `std::atomic<bool> bDone`
- `class FTaskGraph`:
  - `static FTaskGraph& Get()`
  - `void Startup(int workers)` and `void Shutdown()`
  - `FTask* CreateTask(std::function<void()>, ENamedThread)`
  - `void AddPrerequisite(FTask* task, FTask* prereq)`
  - `void Dispatch(FTask*)`, which queues the task when `RemainingPrereqs == 0`
  - `void WaitUntilTasksComplete(const std::vector<FTask*>&)`, which drains the game-thread queue while waiting
  - `void ReleaseFrameTasks()`
- `FTickFunction` additions:
  - `bool bRunOnAnyThread = false`
  - `void AddPrerequisite(FTickFunction* other)` and `void RemovePrerequisite(FTickFunction* other)`
  - internal `visitedFrame`, `queuedFrame`, `ActualTickGroup` and `FTask* FrameTask`
- `struct FEndPhysicsTickFunction : FTickFunction { UWorld* Target; }` in TG_EndPhysics.
- `struct FPhysicsBodyState`, plus `UPhysicsWorld::GatherBodies(UScene&) -> std::vector<FPhysicsBodyState>`, `static void Step(std::vector<FPhysicsBodyState>&, float dt, const FPhysicsStepParams&)` and `ApplyResults(UScene&, const std::vector<FPhysicsBodyState>&)`.

- [ ] Step 1: Write the failing graph tests in the standalone tick test:
  - (a) Prerequisite order holds across registration order.
  - (b) Cross-group demotion, including a prerequisite in TG_StartPhysics pushing the dependent to TG_DuringPhysics.
  - (c) A cycle A↔B warns once, both tick once and nothing hangs.
  - (d) A prerequisite destroyed by an earlier tick in the same group does not crash, and the dependent ticks once.
  - (e) Pause, TickInterval and Time Dilation give the same call counts and deltas as R3 for a recorded scenario.
- [ ] Step 2: Implement `FTaskGraph` with workers started but unused in stage 1, and the `FTickFunction` additions. Then implement `StartFrame` as the DFS (`QueueTickFunction`-style) and `RunTickGroup` (dispatch zero-counter tasks, then `WaitUntilTasksComplete`).
  - Every task gets `ENamedThread::GameThread` in stage 1, even when `bRunOnAnyThread` is set.
  - `FTaskGraph::Startup` is called in `UWorld` init when not already started. `Shutdown` is called at process exit through a static guard.
  - Do not touch `Engine/Framework/**` (batch 11 owns it). Note in the report that batch 12 bundle P or later moves Startup into `Engine::Init`.
- [ ] Step 3: Physics split (Ruling 1), run inline:
  - `FStartPhysicsTickFunction` does Gather plus Step.
  - `FEndPhysicsTickFunction` does Apply.
  - Expected: physics results are bitwise identical to before. Compare the positions and velocities of a falling/colliding scenario over 300 steps, recorded before the change.
- [ ] Step 4: Add the asserts from Global Constraints.
- [ ] Step 5: Build. Run the standalone suite, ScriptPackagingTest, and the editor/game boot and workflow tests. Expected: everything passes and the new tests pass.
- [ ] Step 6: Write `task-1-report.md` (no commit).

**Bundle O review:** Neon formal review, fixes, recheck, commit.

---

## Bundle P — stage 2, workers (Task 2, W-U)

### Task 2: AnyThread ticks and physics on workers, overlap stats

**Files:**
- `Engine/Threading/FTaskGraph.*`
- `Engine/World/FTickTaskManager.*`
- `Engine/World/TickFunction.*`
- `Engine/World/UWorld.*`
- `Engine/Physics/UPhysicsWorld.*`
- `Engine/Framework/Engine.cpp`, only to move `FTaskGraph::Startup` into `Engine::Init` before the render thread. This is allowed only after batch 11 is committed; otherwise leave it in UWorld.
- The tick test from Task 1.

- [ ] Step 1: `bRunOnAnyThread` tasks get `ENamedThread::AnyThread`. Script ticks are forced to GameThread (Ruling 3).
  - The physics Step task is AnyThread with no game-side reads.
  - `FEndPhysicsTickFunction` has the Start task as an implicit prerequisite and waits for the Step task's completion.
- [ ] Step 2: Overlap stats published by `UWorld`:
  - per frame: `physicsStepMs`, `duringPhysicsGameThreadMs`, `physicsOverlapMs`, `anyThreadTicks`
  - cumulative: `workerTasksExecuted`
- [ ] Step 3: Extend the tests:
  - (f) The physics scenario is bitwise equal to stage 1 over 300 steps.
  - (g) A `bRunOnAnyThread` tick runs on a non-game thread, and a game tick with it as a prerequisite sees its result.
  - (h) A debug-only test that a setter called from a worker trips the assert. Use a death-test-style subprocess, or skip with a note if the harness cannot.
  - (i) In a scene with physics bodies and DuringPhysics ticks, `physicsOverlapMs > 0` in at least half of 300 frames.
- [ ] Step 4: Build. Run the standalone suite, ScriptPackagingTest, and the boot and workflow tests. Expected: all pass.
- [ ] Step 5: Write `task-2-report.md` (no commit).

**Bundle P review:** Neon formal review, fixes, recheck, commit.
