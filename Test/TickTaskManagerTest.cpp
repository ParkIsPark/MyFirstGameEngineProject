// Build/run from repository root in a VS2022 x86 developer prompt:
// cl /nologo /utf-8 /std:c++17 /EHsc Test\TickTaskManagerTest.cpp Engine\World\FTickTaskManager.cpp /Fo:%TEMP%\ /Fe:%TEMP%\TickTaskManagerTest.exe
// %TEMP%\TickTaskManagerTest.exe
#include "../Engine/World/FTickTaskManager.h"
#include "../Engine/World/UWorld.h"
#include "../Engine/World/AActor.h"
#include "../Engine/Physics/UBoxComponent.h"
#include "../Engine/Physics/USphereComponent.h"
#include "../Engine/Script/UScriptComponent.h"
#include "../Engine/Threading/FTaskGraph.h"
#include <cassert>
#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <sstream>
#include <atomic>
#include <thread>
#include <cstring>
#include <vector>
#if defined(_DEBUG)
#include <crtdbg.h>
#include <cstdlib>
#include <process.h>
#endif
#include "../Engine/Render/RenderingThread.h"

struct FTestTick : FTickFunction {
    std::function<void(float)> Action;
    FTestTick() { bCanEverTick = true; }
    void ExecuteTick(float delta, ELevelTick) override { Action(delta); }
};

struct FDuringPhysicsActor : AActor {
    float observedY = 0.f;
    FDuringPhysicsActor() {
        SetPhysics(new UBoxComponent());
        SetActorLocation({0.f, 10.f, 0.f});
        PrimaryActorTick.bCanEverTick = true;
        PrimaryActorTick.TickGroup = TG_DuringPhysics;
    }
    void Tick(float) override {
        observedY = GetActorLocation().y;
        SetActorLocation({1.f, 42.f, 0.f});
    }
};

struct FOverlapActor : AActor {
    FOverlapActor() { PrimaryActorTick.bCanEverTick = true; PrimaryActorTick.TickGroup = TG_DuringPhysics; }
    void Tick(float) override {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(2);
        volatile unsigned value = 0;
        while (std::chrono::steady_clock::now() < end) ++value;
    }
};

struct FStopPhysicsActor : AActor {
    UWorld* world;
    int calls = 0;
    explicit FStopPhysicsActor(UWorld* target) : world(target) {
        PrimaryActorTick.bCanEverTick = true; PrimaryActorTick.TickGroup = TG_DuringPhysics;
    }
    void Tick(float) override { ++calls; world->EndPlay(); }
};

struct FConcurrentComponent : UActorComponent {
    std::atomic<bool>* entered = nullptr;
    std::atomic<bool>* release = nullptr;
    FConcurrentComponent() {
        PrimaryComponentTick.bCanEverTick = true;
        PrimaryComponentTick.bRunOnAnyThread = true;
    }
    std::string_view TypeName() const override { return "ConcurrentTest"; }
    void Tick(float) override {
        *entered = true;
        while (!release->load()) std::this_thread::yield();
    }
};
struct FConcurrentActor : AActor {
    std::atomic<bool> entered{false}, release{false};
    std::uint64_t before = 0;
    FConcurrentActor() { PrimaryActorTick.bCanEverTick = true; }
    void Tick(float) override {
        while (!entered.load()) std::this_thread::yield();
        release = true;
        while (FTaskGraph::Get().WorkerTasksExecuted() == before) std::this_thread::yield();
    }
};

#if defined(TICK_GRAPH_OWNER_TEST)
int main()
{
#ifdef _DEBUG
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    auto& graph = FTaskGraph::Get();
    int ownerA = 0, ownerB = 0, producerCalls = 0, consumerCalls = 0;
    auto* producer = graph.CreateTask([&] { ++producerCalls; }, ENamedThread::GameThread, &ownerA);
    auto* consumer = graph.CreateTask([&] { ++consumerCalls; }, ENamedThread::GameThread, &ownerB);
    graph.AddPrerequisite(consumer, producer);
#ifndef NDEBUG
    return 2; // The owner mismatch must assert before reaching this point.
#else
    if (consumer->RemainingPrereqs != 0 || !producer->Subsequents.empty()) return 3;
    graph.Dispatch(consumer); graph.WaitUntilTasksComplete({consumer});
    if (consumerCalls != 1) return 4;
    graph.ReleaseFrameTasks({consumer});
    graph.Dispatch(producer); graph.WaitUntilTasksComplete({producer});
    if (producerCalls != 1 || !producer->Subsequents.empty()) return 5;
    graph.ReleaseFrameTasks({producer});
    std::cout << "cross-owner prerequisite rejected: PASS\n";
    return 0;
#endif
}
#else
int main(int argc, char** argv)
{
#if defined(_DEBUG)
    if (argc > 1 && std::strcmp(argv[1], "--worker-assert") == 0) {
        _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
        (void)IsInGameThread();
        UWorld world;
        USceneComponent component;
        auto& graph = FTaskGraph::Get();
        FTask* task = graph.CreateTask([&] { component.SetRelativeLocation({1,2,3}); }, ENamedThread::AnyThread);
        graph.Dispatch(task); graph.WaitUntilTasksComplete({task});
        return 2;
    }
    const intptr_t deathStatus = _spawnl(_P_WAIT, argv[0], argv[0], "--worker-assert", nullptr);
    assert(deathStatus == 3);
#endif
    {
        auto& graph = FTaskGraph::Get();
        std::vector<int> calls;
        auto* prerequisite = graph.CreateTask([&] { calls.push_back(1); }, ENamedThread::GameThread);
        auto* dependentTask = graph.CreateTask([&] { calls.push_back(2); }, ENamedThread::GameThread);
        graph.AddPrerequisite(dependentTask, prerequisite);
        graph.Dispatch(prerequisite); graph.Dispatch(dependentTask);
        graph.WaitUntilTasksComplete({dependentTask});
        assert((calls == std::vector<int>{1,2}));
        graph.ReleaseFrameTasks();
    }
    {
        USceneComponent source, destination;
        source.PrimaryComponentTick.bRunOnAnyThread = true;
        destination = source;
        assert(destination.PrimaryComponentTick.bRunOnAnyThread);
    }
    FTickTaskManager manager;
    {
        FTestTick worker, game;
        std::atomic<int> result{0};
        const auto gameThread = std::this_thread::get_id();
        std::atomic<bool> wasWorker{false};
        worker.bRunOnAnyThread = true;
        worker.Action = [&](float) { wasWorker = std::this_thread::get_id() != gameThread; result = 42; };
        game.Action = [&](float) { assert(result == 42 && wasWorker); };
        game.AddPrerequisite(&worker);
        manager.AddTickFunction(&game); manager.AddTickFunction(&worker);
        manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.EndFrame();
        assert(wasWorker && result == 42 && manager.AnyThreadTicks() == 1);
        manager.RemoveTickFunction(&game); manager.RemoveTickFunction(&worker);
    }
    FTestTick pre, start, post;
    std::vector<int> order;
    pre.Action = [&](float) { order.push_back(1); };
    start.TickGroup = TG_StartPhysics; start.Action = [&](float) { order.push_back(2); };
    post.TickGroup = TG_PostPhysics; post.Action = [&](float) { order.push_back(3); };
    manager.AddTickFunction(&post); manager.AddTickFunction(&start); manager.AddTickFunction(&pre);
    manager.StartFrame(.1f, LEVELTICK_All, false);
    manager.RunTickGroup(TG_PrePhysics); manager.RunTickGroup(TG_StartPhysics); manager.RunTickGroup(TG_PostPhysics); manager.EndFrame();
    assert((order == std::vector<int>{1, 2, 3}));
    manager.RemoveTickFunction(&pre); manager.RemoveTickFunction(&start); manager.RemoveTickFunction(&post);

    FTestTick interval; std::vector<float> deltas;
    interval.TickInterval = .5f; interval.Action = [&](float delta) { deltas.push_back(delta); };
    manager.AddTickFunction(&interval);
    for (int i = 0; i < 10; ++i) { manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.EndFrame(); }
    assert(deltas.size() == 2 && std::abs(deltas[0] - .5f) < 1.e-5f && std::abs(deltas[1] - .5f) < 1.e-5f);
    manager.RemoveTickFunction(&interval);

    FTestTick normal, paused; int normalCount = 0, pausedCount = 0;
    normal.Action = [&](float) { ++normalCount; }; paused.Action = [&](float) { ++pausedCount; }; paused.bTickEvenWhenPaused = true;
    manager.AddTickFunction(&normal); manager.AddTickFunction(&paused);
    manager.StartFrame(.1f, LEVELTICK_PauseTick, true); manager.RunTickGroup(TG_PrePhysics); manager.EndFrame();
    assert(normalCount == 0 && pausedCount == 1);
    manager.RemoveTickFunction(&normal); manager.RemoveTickFunction(&paused);

    FTestTick adder, added; int addedCount = 0;
    adder.Action = [&](float) { manager.AddTickFunction(&added); }; added.Action = [&](float) { ++addedCount; };
    added.TickGroup = TG_PostPhysics; manager.AddTickFunction(&adder);
    manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.RunTickGroup(TG_PostPhysics); manager.EndFrame();
    assert(addedCount == 0);
    manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.RunTickGroup(TG_PostPhysics); manager.EndFrame();
    assert(addedCount == 1);
    manager.RemoveTickFunction(&adder); manager.RemoveTickFunction(&added);

    FTestTick remover, removed; int removedCount = 0;
    remover.Action = [&](float) { manager.RemoveTickFunction(&removed); }; removed.Action = [&](float) { ++removedCount; };
    removed.TickGroup = TG_PostPhysics; manager.AddTickFunction(&remover); manager.AddTickFunction(&removed);
    manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.RunTickGroup(TG_PostPhysics); manager.EndFrame();
    assert(removedCount == 0);
    manager.RemoveTickFunction(&remover); manager.RemoveTickFunction(&removed);

    FTestTick first, dependent; order.clear();
    first.Action = [&](float) { order.push_back(1); };
    dependent.Action = [&](float) { order.push_back(2); };
    dependent.AddPrerequisite(&first);
    manager.AddTickFunction(&dependent); manager.AddTickFunction(&first);
    manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.EndFrame();
    assert((order == std::vector<int>{1, 2}));
    manager.RemoveTickFunction(&first); manager.RemoveTickFunction(&dependent);

    FTestTick physics, later; order.clear();
    physics.TickGroup = TG_StartPhysics; physics.Action = [&](float) { order.push_back(1); };
    later.Action = [&](float) { order.push_back(2); }; later.AddPrerequisite(&physics);
    manager.AddTickFunction(&later); manager.AddTickFunction(&physics);
    manager.StartFrame(.1f, LEVELTICK_All, false);
    manager.RunTickGroup(TG_PrePhysics); assert(order.empty());
    manager.RunTickGroup(TG_StartPhysics); assert((order == std::vector<int>{1}));
    manager.RunTickGroup(TG_DuringPhysics); assert((order == std::vector<int>{1, 2})); manager.EndFrame();
    manager.RemoveTickFunction(&physics); manager.RemoveTickFunction(&later);

    FTestTick a, b; order.clear(); a.Action = [&](float) { order.push_back(1); };
    b.Action = [&](float) { order.push_back(2); }; a.AddPrerequisite(&b); b.AddPrerequisite(&a);
    manager.AddTickFunction(&a); manager.AddTickFunction(&b);
    std::ostringstream cycleWarning;
    auto* previousError = std::cerr.rdbuf(cycleWarning.rdbuf());
    manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.EndFrame();
    std::cerr.rdbuf(previousError);
    const std::string warning = "[Tick] prerequisite cycle; dropping edge\n";
    assert(cycleWarning.str() == warning);
    assert(order.size() == 2 && order[0] != order[1]);
    manager.RemoveTickFunction(&a); manager.RemoveTickFunction(&b);

    FTestTick killer, survivor; auto victim = std::make_unique<FTestTick>(); int survived = 0;
    killer.Action = [&](float) { victim.reset(); }; victim->Action = [&](float) { assert(false); };
    survivor.Action = [&](float) { ++survived; }; survivor.AddPrerequisite(victim.get());
    manager.AddTickFunction(&killer); manager.AddTickFunction(&survivor); manager.AddTickFunction(victim.get());
    manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.EndFrame();
    assert(survived == 1);
    manager.RemoveTickFunction(&killer); manager.RemoveTickFunction(&survivor);

    {
        auto victimWorker = std::make_unique<FTestTick>();
        FTestTick destroyer, dependentWorker;
        std::atomic<bool> started{false}, finished{false};
        int completed = 0;
        victimWorker->bRunOnAnyThread = true;
        victimWorker->Action = [&](float) {
            started = true; std::this_thread::sleep_for(std::chrono::milliseconds(10)); finished = true;
        };
        destroyer.Action = [&](float) {
            while (!started) std::this_thread::yield();
            manager.RemoveTickFunction(victimWorker.get()); victimWorker.reset();
        };
        dependentWorker.AddPrerequisite(victimWorker.get());
        dependentWorker.Action = [&](float) { assert(finished); ++completed; };
        manager.AddTickFunction(victimWorker.get()); manager.AddTickFunction(&destroyer); manager.AddTickFunction(&dependentWorker);
        manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.EndFrame();
        assert(completed == 1);
        manager.RemoveTickFunction(&destroyer); manager.RemoveTickFunction(&dependentWorker);
    }

    {
        UScriptComponent script;
        auto& tick = script.PrimaryComponentTick;
        tick.Target = &script; tick.bCanEverTick = true; tick.bRunOnAnyThread = true;
        manager.AddTickFunction(&tick);
        manager.StartFrame(.1f, LEVELTICK_All, false);
        assert(!tick.bRunOnAnyThread);
        manager.RunTickGroup(TG_PrePhysics); manager.EndFrame();
        manager.RemoveTickFunction(&tick);
    }

    {
        auto idle = std::make_unique<UWorld>();
        FTickTaskManager outer, inner;
        FTestTick outerFirst, outerSecond, innerTick;
        std::vector<int> sequence;
        innerTick.Action = [&](float) { sequence.push_back(2); };
        inner.AddTickFunction(&innerTick);
        outerFirst.Action = [&](float) {
            sequence.push_back(1);
            idle.reset();
            inner.StartFrame(.1f, LEVELTICK_All, false);
            inner.RunTickGroup(TG_PrePhysics);
            inner.EndFrame();
            sequence.push_back(3);
        };
        outerSecond.Action = [&](float) { sequence.push_back(4); };
        outer.AddTickFunction(&outerFirst); outer.AddTickFunction(&outerSecond);
        outer.StartFrame(.1f, LEVELTICK_All, false);
        outer.RunTickGroup(TG_PrePhysics); outer.EndFrame();
        assert((sequence == std::vector<int>{1, 2, 3, 4}));
    }

    FTestTick slow, follower; std::vector<float> slowDeltas, followerDeltas;
    slow.TickInterval = .1f; slow.Action = [&](float d) { slowDeltas.push_back(d); };
    follower.Action = [&](float d) { followerDeltas.push_back(d); }; follower.AddPrerequisite(&slow);
    manager.AddTickFunction(&follower); manager.AddTickFunction(&slow);
    for (int i=0; i<5; ++i) {
        const bool paused = i==2;
        manager.StartFrame(.1f * .5f, paused ? LEVELTICK_PauseTick : LEVELTICK_All, paused);
        manager.RunTickGroup(TG_PrePhysics); manager.EndFrame();
    }
    assert(slowDeltas.size()==2 && followerDeltas.size()==4);
    for (float d : slowDeltas) assert(std::abs(d-.1f)<1.e-6f);
    for (float d : followerDeltas) assert(std::abs(d-.05f)<1.e-6f);
    manager.RemoveTickFunction(&slow); manager.RemoveTickFunction(&follower);
    {
        UWorld world;
        auto* body = new FDuringPhysicsActor();
        world.Spawn(body); world.BeginPlay(); world.Tick(.1f);
        assert(body->observedY == 10.f && body->GetActorLocation().y < 10.f);
        world.EndPlay();
    }
    {
        UWorld world;
        auto* stopper = new FStopPhysicsActor(&world); world.Spawn(stopper);
        for (int i=0; i<32; ++i) {
            auto* body = new AActor(); body->SetPhysics(new UBoxComponent());
            body->SetActorLocation({static_cast<float>(i*4), 10.f, 0.f}); world.Spawn(body);
        }
        world.BeginPlay(); world.Tick(.1f); world.Tick(.1f);
        assert(stopper->calls == 1 && world.TickParallelStats().workerTasksExecuted > 0);
    }
    {
        UWorld inlineWorld, threadedWorld;
        inlineWorld.GetPhysics().enableFloor = threadedWorld.GetPhysics().enableFloor = true;
        auto createBodies = [](UWorld& world) {
            auto* box = new AActor(); box->SetPhysics(new UBoxComponent()); box->SetActorLocation({0,4,0}); world.Spawn(box);
            auto* sphere = new AActor(); sphere->SetPhysics(new USphereComponent()); sphere->SetActorLocation({0,7,0}); world.Spawn(sphere);
        };
        createBodies(inlineWorld); createBodies(threadedWorld); threadedWorld.BeginPlay();
        for (int i=0; i<300; ++i) {
            inlineWorld.GetPhysics().Tick(1.f/60.f, inlineWorld.GetScene());
            threadedWorld.Tick(1.f/60.f);
            for (size_t j=0; j<2; ++j) {
                auto* a=inlineWorld.GetScene().Actors[j]; auto* b=threadedWorld.GetScene().Actors[j];
                glm::vec3 pa=a->GetActorLocation(), pb=b->GetActorLocation();
                assert(std::memcmp(&pa, &pb, sizeof(pa)) == 0);
                assert(std::memcmp(&a->physics->velocity, &b->physics->velocity, sizeof(glm::vec3)) == 0);
            }
        }
        assert(threadedWorld.TickParallelStats().workerTasksExecuted >= 300);
        threadedWorld.EndPlay();
    }
    {
        UWorld world;
        world.Spawn(new FOverlapActor());
        for (int i=0; i<64; ++i) {
            auto* body = new AActor(); body->SetPhysics(new UBoxComponent());
            body->SetActorLocation({static_cast<float>(i*4), 20.f, 0.f}); world.Spawn(body);
        }
        world.BeginPlay();
        int overlapFrames = 0;
        for (int i=0; i<300; ++i) {
            world.Tick(1.f/60.f);
            if (world.TickParallelStats().physicsOverlapMs > 0) ++overlapFrames;
        }
        std::cout << "physics overlap frames: " << overlapFrames << "/300\n";
        assert(overlapFrames >= 150);
        world.EndPlay();
    }
    {
        UWorld world;
        auto* parent = new AActor(); parent->SetPhysics(new UBoxComponent());
        parent->SetActorLocation({0.f,10.f,0.f}); world.Spawn(parent);
        auto* child = new AActor(); child->SetPhysics(new UBoxComponent());
        child->RootComponent->AttachTo(parent->RootComponent);
        child->RootComponent->SetRelativeLocation({0.f,3.f,0.f}); world.Spawn(child);
        world.GetPhysics().Tick(.1f, world.GetScene());
        assert(std::abs(parent->GetActorLocation().y - 9.902f) < 1.e-5f);
        assert(std::abs(child->GetActorLocation().y - 12.804f) < 1.e-5f);
    }
    {
        UWorld world;
        auto* actor = new FConcurrentActor();
        auto& component = actor->AddComponent<FConcurrentComponent>();
        component.entered = &actor->entered; component.release = &actor->release;
        world.Spawn(actor); world.BeginPlay();
        actor->before = FTaskGraph::Get().WorkerTasksExecuted();
        world.Tick(.01f);
        actor->AddComponent<FConcurrentComponent>();
        world.EndPlay();
    }
    {
        auto& graph = FTaskGraph::Get();
        graph.Shutdown(); graph.Startup(1);
        std::atomic<bool> started{false}, release{false}, shuttingDown{false}, shutdownDone{false};
        std::atomic<int> completed{0};
        auto* first = graph.CreateTask([&] {
            started = true;
            while (!release.load()) std::this_thread::yield();
            ++completed;
        }, ENamedThread::AnyThread);
        auto* second = graph.CreateTask([&] { ++completed; }, ENamedThread::AnyThread);
        graph.AddPrerequisite(second, first);
        graph.Dispatch(first); graph.Dispatch(second);
        while (!started.load()) std::this_thread::yield();
        std::thread shutdown([&] { shuttingDown = true; graph.Shutdown(); shutdownDone = true; });
        while (!shuttingDown.load()) std::this_thread::yield();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        assert(!shutdownDone.load());
        release = true; shutdown.join();
        assert(completed == 2 && first->bDone && second->bDone);
        graph.ReleaseFrameTasks();
    }
    std::cout << "tick task manager: PASS\n";
}
#endif
