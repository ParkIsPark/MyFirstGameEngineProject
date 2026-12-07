// Current complete recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name ActorComponentLifecycleTest
// Prerequisite: Engine.sln Debug|Win32. Older direct compile examples follow.
// Build/run from the repository root (PowerShell):
// $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
// $msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find MSBuild\**\Bin\MSBuild.exe | Select-Object -First 1
// & $msbuild Engine.sln /m /p:Configuration=Debug /p:Platform=Win32 /clp:ErrorsOnly
// $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" -arch=x86 >nul && cl /nologo /std:c++17 /EHsc /MDd /DWIN32 /D_DEBUG /Iinclude /IEngine\Serialization /IEngine\World /IEngine\Script /IThirdParty\Lua\5.4.9\src /IEngine\Core /IEngine\Light /IEngine\Mesh /IEngine\Physics /IEngine\Import /IEngine\RayTracing /IEngine\Acceleration Test\ActorComponentLifecycleTest.cpp /Fe:ActorComponentLifecycleTest.exe bin\Engine.lib /link /LIBPATH:lib glew32.lib freeglut.lib glfw3dll.lib opengl32.lib glu32.lib assimp-vc143-mt.lib'; & cmd.exe /d /c $cmd
// $env:Path = "$PWD\bin;$env:Path"; .\ActorComponentLifecycleTest.exe
#include "UActorComponent.h"
#include "AActor.h"
#include "UBoxComponent.h"
#include "ALight.h"
#include "UWorld.h"
#include <algorithm>
#include <cassert>
#include <iostream>
#include <stdexcept>
#include <functional>
#if defined(_MSC_VER) && defined(_DEBUG)
#include <crtdbg.h>
#endif

using Events = std::vector<std::string>;

struct Recorder : UActorComponent {
    Events& events;
    std::string id;
    Recorder(Events& events, std::string id) : events(events), id(std::move(id)) {
        PrimaryComponentTick.bCanEverTick = true;
        events.push_back(this->id + " constructed");
    }
    ~Recorder() override { events.push_back(id + " destroyed"); }
    std::string_view TypeName() const override { return "Recorder"; }
    void BeginPlay() override { events.push_back(id + " begin"); }
    void Tick(float dt) override { assert(dt == 0.25f); events.push_back(id + " tick"); }
    void EndPlay() override { events.push_back(id + " end"); }
};
struct DerivedRecorder : Recorder { using Recorder::Recorder; };
struct RecordingActor : AActor {
    Events& events;
    explicit RecordingActor(Events& events) : events(events) { PrimaryActorTick.bCanEverTick = true; }
    void BeginPlay() override { events.push_back("actor begin"); }
    void Tick(float dt) override { assert(dt == 0.25f); events.push_back("actor tick"); }
    void EndPlay() override { events.push_back("actor end"); }
};
struct CountedBox : UBoxComponent {
    int& destroyed;
    explicit CountedBox(int& destroyed) : destroyed(destroyed) {}
    ~CountedBox() override { ++destroyed; }
};
struct CountedLight : LightComponent {
    int& destroyed;
    explicit CountedLight(int& destroyed) : destroyed(destroyed) {}
    ~CountedLight() override { ++destroyed; }
};

struct CallbackComponent : UActorComponent {
    CallbackComponent() { PrimaryComponentTick.bCanEverTick = true; }
    std::function<void()> callback = [] {};
    std::string_view TypeName() const override { return "Callback"; }
    void BeginPlay() override { callback(); }
    void Tick(float) override { callback(); }
    void EndPlay() override { callback(); }
};

struct MutationActor : AActor {
    std::function<void(MutationActor&)> action;
    std::function<void()> endAction;
    std::function<void()> destructorAction;
    int* destroyed = nullptr;
    MutationActor() { PrimaryActorTick.bCanEverTick = true; }
    ~MutationActor() override { if (destroyed) ++*destroyed; if (destructorAction) destructorAction(); }
    void Tick(float) override { if (action) action(*this); }
    void EndPlay() override { if (endAction) endAction(); }
};

struct MutationTickable : FTickableGameObject {
    UWorld* world;
    std::function<void()> action;
    explicit MutationTickable(UWorld* w) : world(w) {}
    UWorld* GetTickableGameObjectWorld() const override { return world; }
    void Tick(float) override { if (action) action(); }
};

struct LifecycleSubsystem : UTickableWorldSubsystem {
    int ticks = 0;
    void Tick(float) override { ++ticks; }
};

struct OwnedTickableActor : AActor {
    struct Tickable : FTickableGameObject {
        AActor& owner;
        int& ticks;
        Tickable(AActor& actor, int& count) : owner(actor), ticks(count) {}
        UWorld* GetTickableGameObjectWorld() const override { return owner.GetWorld(); }
        void Tick(float) override { ++ticks; }
    } tickable;
    explicit OwnedTickableActor(int& ticks) : tickable(*this, ticks) {}
};

// Catches callback-driven vector invalidation, mutation before rejection, and
// a guard left active after exception unwinding. Test each dispatch entry point.
static void CheckLifecycleMutationRejection()
{
    for (int phase = 0; phase < 3; ++phase)
    {
        for (int operation = 0; operation < 4; ++operation)
        {
            Events events;
            int physicsDestroyed = 0, lightDestroyed = 0, incomingDestroyed = 0;
            USceneComponent incomingParent;
            ALight actor;
            auto& callback = actor.AddComponent<CallbackComponent>();
            actor.SetPhysics(new CountedBox(physicsDestroyed));
            actor.SetLightComponent(new CountedLight(lightDestroyed));
            auto incoming = std::make_unique<CountedLight>(incomingDestroyed);
            incoming->AttachTo(&incomingParent);
            auto* oldPhysics = actor.physics;
            auto* oldLight = actor.lightComp;
            callback.callback = [&] {
                if (operation == 0) actor.AddComponent<Recorder>(events, "forbidden");
                if (operation == 1) actor.SetPhysics(nullptr);
                if (operation == 2) actor.SetLightComponent(incoming.get());
                if (operation == 3) actor.SetPhysics(oldPhysics);
                // Fail here before an unguarded implementation resumes with
                // invalidated vector iterators (rather than relying on a crash).
                assert(false && "structural mutation was accepted during lifecycle dispatch");
            };
            auto dispatch = [&] {
                if (phase == 0) actor.DispatchBeginPlay();
                if (phase == 1) actor.DispatchTick(0.25f);
                if (phase == 2) actor.DispatchEndPlay();
            };
            bool rejected = false;
            try { dispatch(); } catch (const std::logic_error&) { rejected = true; }
            assert(rejected);
            assert(events.empty()); // AddComponent must reject before construction
            assert(actor.Components().size() == 3);
            assert(actor.Components()[0].get() == &callback);
            assert(actor.Components()[1].get() == oldPhysics);
            assert(actor.Components()[2].get() == oldLight);
            assert(actor.physics == oldPhysics && actor.lightComp == oldLight);
            assert(oldPhysics->GetOwner() == &actor && oldLight->GetOwner() == &actor);
            assert(physicsDestroyed == 0 && lightDestroyed == 0 && incomingDestroyed == 0);
            assert(incoming->GetOwner() == nullptr && incoming->attachParent == &incomingParent);
            assert(incomingParent.children.size() == 1 && incomingParent.children[0] == incoming.get());
            assert(actor.RootComponent->children.size() == 1 && actor.RootComponent->children[0] == oldLight);
            assert(oldLight->attachParent == actor.RootComponent);

            callback.callback = [] {};
            actor.AddComponent<Recorder>(events, "recovered"); // exception reset the guard
            dispatch();
            const char* expected[] = {"recovered begin", "recovered tick", "recovered end"};
            assert((events == Events{"recovered constructed", expected[phase]}));
            actor.SetPhysics(nullptr); // successful dispatch also reset the guard
            assert(physicsDestroyed == 1 && actor.physics == nullptr);
        }
    }
    {
        AActor actor;
        auto& callback = actor.AddComponent<CallbackComponent>();
        callback.callback = [&] { actor.SetPhysics(nullptr); };
        bool rejected = false;
        try { actor.DispatchBeginPlay(); } catch (const std::logic_error&) { rejected = true; }
        assert(rejected && actor.physics == nullptr);
    }
}

// Production breaks caught: missing adoption/owner assignment, wrong insertion
// order, disabled dispatch, wrong actor/component ordering, double destruction,
// failed foreign-owner rejection, and broken typed lookup. Expectations below
// are literal event sequences and counts, independent of production helpers.
int main() {
#if defined(_MSC_VER) && defined(_DEBUG)
    _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_CHECK_ALWAYS_DF | _CRTDBG_LEAK_CHECK_DF);
    _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
#endif
    CheckLifecycleMutationRejection();
    Events events;
    {
        RecordingActor actor(events);
        assert(actor.RootComponent->GetOwner() == &actor);
        assert(actor.Components().size() == 1 && actor.Components()[0].get() == actor.RootComponent);
        auto& first = actor.AddComponent<DerivedRecorder>(events, "first");
        auto& disabled = actor.AddComponent<Recorder>(events, "disabled");
        auto& last = actor.AddComponent<Recorder>(events, "last");
        assert(first.GetOwner() == &actor && last.GetOwner() == &actor);
        assert(first.IsEnabled());
        disabled.SetEnabled(false);
        assert(!disabled.IsEnabled());
        assert(actor.Components().size() == 4);
        assert(actor.Components()[1].get() == &first);
        assert(actor.Components()[2].get() == &disabled);
        assert(actor.Components()[3].get() == &last);
        assert(actor.FindComponent<Recorder>() == &first);
        assert(actor.FindComponent<DerivedRecorder>() == &first);
        assert(actor.FindComponent<USceneComponent>() == actor.RootComponent);
        actor.DispatchBeginPlay();
        actor.DispatchTick(0.25f);
        actor.DispatchEndPlay();
        assert((events == Events{"first constructed", "disabled constructed", "last constructed",
            "actor begin", "first begin", "last begin", "actor tick", "first tick", "last tick",
            "first end", "last end", "actor end"}));
        disabled.SetEnabled(true);
        events.clear();
        actor.DispatchTick(0.25f);
        assert((events == Events{"actor tick", "first tick", "disabled tick", "last tick"}));
    }
    for (const auto* id : {"first destroyed", "disabled destroyed", "last destroyed"})
        assert(std::count(events.begin(), events.end(), id) == 1);

    int oldDestroyed = 0, newDestroyed = 0;
    {
        AActor actor, foreign;
        auto* old = new CountedBox(oldDestroyed);
        actor.SetPhysics(old);
        assert(old->GetOwner() == &actor && actor.physics == old);
        bool rejected = false;
        try { foreign.SetPhysics(old); } catch (const std::invalid_argument&) { rejected = true; }
        assert(rejected && foreign.physics == nullptr && old->GetOwner() == &actor);
        assert(oldDestroyed == 0 && actor.Components().size() == 1 && foreign.Components().size() == 1);
        actor.SetPhysics(old); // repeated adoption cannot duplicate ownership
        assert(actor.Components().size() == 1 && oldDestroyed == 0);
        auto* replacement = new CountedBox(newDestroyed);
        actor.SetPhysics(replacement);
        assert(oldDestroyed == 1 && actor.physics == replacement && actor.Components().size() == 1);
        actor.SetActorLocation({1, 2, 3});
        replacement->velocity = {4, 0, 0};
        replacement->Integrate(0.5f);
        assert(actor.GetActorLocation().x == 3);
        actor.SetPhysics(nullptr);
        assert(newDestroyed == 1 && actor.physics == nullptr && actor.Components().size() == 1 && actor.GetRootComponent());
    }
    assert(oldDestroyed == 1 && newDestroyed == 1);
    int lightDestroyed = 0;
    {
        ALight actor(new CountedLight(lightDestroyed));
        assert(actor.lightComp->GetOwner() == &actor);
        assert(actor.lightComp->attachParent == actor.RootComponent);
        assert(actor.Components().size() == 2);
        actor.SetActorLocation({5, 0, 0});
        assert(actor.lightComp->GetWorldLocation().x == 5);
        bool rejected = false;
        try { ALight foreign(actor.lightComp); } catch (const std::invalid_argument&) { rejected = true; }
        assert(rejected && lightDestroyed == 0 && actor.lightComp->GetOwner() == &actor);
    }
    assert(lightDestroyed == 1);

    // Copying an editor component must not copy ownership or hierarchy links;
    // otherwise adoption rejects the clone or corrupts the source scene graph.
    {
        ALight source(new LightComponent);
        source.SetActorLocation({10, 0, 0});
        source.lightComp->SetRelativeLocation({2, 0, 0});
        source.lightComp->SetEnabled(false);
        USceneComponent child;
        child.AttachTo(source.lightComp);
        assert(source.lightComp->GetWorldLocation().x == 12);
        auto copy = std::make_unique<LightComponent>(*source.lightComp);
        assert(copy->GetOwner() == nullptr && copy->attachParent == nullptr && copy->children.empty());
        assert(!copy->IsEnabled() && copy->GetWorldLocation().x == 2);
        ALight clone(copy.release());
        assert(clone.lightComp->GetOwner() == &clone && source.RootComponent->children.size() == 1);
        assert(child.attachParent == source.lightComp);
        *clone.lightComp = *source.lightComp;
        assert(clone.lightComp->GetOwner() == &clone && clone.lightComp->attachParent == clone.RootComponent);
        source.SetLightComponent(nullptr);
        assert(child.attachParent == nullptr);
        assert(child.GetWorldLocation().x == 0);
    }

    // Deleting a scene parent must invalidate a surviving child's world cache.
    {
        USceneComponent child;
        {
            AActor actor;
            auto& parent = actor.AddComponent<USceneComponent>();
            parent.SetRelativeLocation({9, 0, 0});
            child.AttachTo(&parent);
            assert(child.GetWorldLocation().x == 9);
        }
        assert(child.attachParent == nullptr && child.GetWorldLocation().x == 0);
    }
    // A direct virtual Tick call in UWorld silently skips component scripts.
    events.clear();
    {
        UWorld world;
        auto* actor = new RecordingActor(events);
        actor->AddComponent<Recorder>(events, "world component");
        world.Spawn(actor);
        world.BeginPlay();
        world.Tick(0.25f);
        world.EndPlay();
        assert((events == Events{"world component constructed", "actor begin", "world component begin",
            "actor tick", "world component tick", "world component end", "actor end"}));
    }
    assert(events.back() == "world component destroyed");
    {
        UWorld world;
        int spawnedTicks = 0, victimTicks = 0, victimDestroyed = 0, selfDestroyed = 0;
        auto* spawner = new MutationActor();
        auto* victim = new MutationActor();
        victim->PrimaryActorTick.TickGroup = TG_PostPhysics;
        victim->destroyed = &victimDestroyed;
        victim->action = [&](MutationActor&) { ++victimTicks; };
        bool spawnedOnce = false;
        spawner->action = [&](MutationActor& self) {
            if (spawnedOnce) return;
            spawnedOnce = true;
            auto* spawned = new MutationActor();
            spawned->action = [&](MutationActor&) { ++spawnedTicks; };
            world.Spawn(spawned);
            assert(world.Destroy(victim));
        };
        auto* self = new MutationActor(); self->destroyed = &selfDestroyed;
        self->action = [&](MutationActor& actor) {
            assert(world.Destroy(&actor));
            assert(selfDestroyed == 0 && victimDestroyed == 1);
        };
        world.Spawn(spawner); world.Spawn(victim); world.Spawn(self); world.BeginPlay();
        world.Tick(0.1f);
        assert(spawnedTicks == 0 && victimTicks == 0 && victimDestroyed == 1 && selfDestroyed == 1);
        world.Tick(0.1f); assert(spawnedTicks == 1);

        auto* tickableVictim = new MutationActor();
        world.Spawn(tickableVictim);
        MutationTickable tickable(&world);
        bool removedByTickable = false;
        int tickableSpawnTicks = 0;
        tickable.action = [&] {
            if (!removedByTickable) {
                assert(world.Destroy(tickableVictim));
                auto* spawned = new MutationActor();
                spawned->action = [&](MutationActor&) { ++tickableSpawnTicks; };
                world.Spawn(spawned);
                removedByTickable = true;
            }
        };
        world.Tick(0.1f);
        assert(tickableSpawnTicks == 0);
        world.Tick(0.1f); assert(tickableSpawnTicks == 1);
        int timerCalls = 0;
        auto timer = world.GetTimerManager().SetTimer([&] { ++timerCalls; }, 0.1f, true);
        FTimerHandle endTimer;
        spawner->endAction = [&] { endTimer = world.GetTimerManager().SetTimer([&] { ++timerCalls; }, 0.1f, true); };
        world.EndPlay(); assert(!world.GetTimerManager().IsTimerActive(timer) && !world.GetTimerManager().IsTimerActive(endTimer));
        world.BeginPlay(); world.Tick(0.1f); assert(timerCalls == 0); world.EndPlay();
    }
    {
        UWorld world;
        LifecycleSubsystem subsystem;
        FTickableGameObject::TickObjects(&world, LEVELTICK_All, false, 0.1f);
        assert(subsystem.ticks == 0);
        subsystem.Initialize(world);
        FTickableGameObject::TickObjects(&world, LEVELTICK_All, false, 0.1f);
        assert(subsystem.ticks == 1);
        subsystem.Deinitialize();
        FTickableGameObject::TickObjects(&world, LEVELTICK_All, false, 0.1f);
        assert(subsystem.ticks == 1);
    }
    {
        UWorld world;
        int actorEnds = 0, tickableTicks = 0, postTicks = 0, timerCallbacks = 0;
        auto* actor = new MutationActor();
        actor->endAction = [&] { ++actorEnds; };
        auto* post = new MutationActor(); post->PrimaryActorTick.TickGroup = TG_PostUpdateWork;
        post->action = [&](MutationActor&) { ++postTicks; };
        MutationTickable tickable(&world); tickable.action = [&] { ++tickableTicks; };
        world.Spawn(actor); world.Spawn(post); world.BeginPlay();
        const auto stop = [&] { ++timerCallbacks; world.EndPlay(); assert(actorEnds == 0); };
        world.GetTimerManager().SetTimer(stop, .1f, false);
        world.GetTimerManager().SetTimer(stop, .1f, false);
        world.Tick(.1f);
        assert(actorEnds == 1 && timerCallbacks == 1 && tickableTicks == 0 && postTicks == 0);
        world.Tick(.1f); assert(actorEnds == 1 && tickableTicks == 0);
    }
    {
        UWorld world;
        int secondTicks = 0, ends = 0;
        auto* first = new MutationActor(); auto* second = new MutationActor();
        first->action = [&](MutationActor&) { world.EndPlay(); assert(ends == 0); };
        first->endAction = [&] { ++ends; };
        second->action = [&](MutationActor&) { ++secondTicks; };
        world.Spawn(first); world.Spawn(second); world.BeginPlay(); world.Tick(.1f);
        assert(ends == 1 && secondTicks == 0);
    }
    {
        UWorld world;
        int destroyed = 0; bool rejected = false, deletingRejected = false;
        auto* first = new MutationActor(); auto* second = new MutationActor();
        first->destroyed = &destroyed; second->destroyed = &destroyed;
        first->destructorAction = [&] {
            try { world.Spawn(first); } catch (const std::logic_error&) { deletingRejected = true; }
            assert(world.Destroy(second));
        };
        world.Spawn(first); world.Spawn(second); world.BeginPlay();
        world.GetTimerManager().SetTimer([&] {
            assert(world.Destroy(first));
            try { world.Spawn(first); } catch (const std::logic_error&) { rejected = true; }
        }, .1f, false);
        world.Tick(.1f); assert(destroyed == 2 && rejected && deletingRejected && world.GetScene().Actors.empty());
        world.EndPlay();
    }
    {
        UWorld world; int ticks = 0;
        auto* owner = new OwnedTickableActor(ticks);
        world.Spawn(owner); world.BeginPlay();
        world.GetTimerManager().SetTimer([&] { assert(world.Destroy(owner)); }, .1f, false);
        world.Tick(.1f); assert(ticks == 0); world.EndPlay();
    }
    {
        UWorld world; int secondTicks = 0;
        MutationTickable first(&world), second(&world);
        first.action = [&] { world.EndPlay(); };
        second.action = [&] { ++secondTicks; };
        world.BeginPlay(); world.Tick(.1f); assert(secondTicks == 0);
    }
#if defined(_MSC_VER) && defined(_DEBUG)
    assert(_CrtCheckMemory());
#endif
    std::cout << "actor component lifecycle: PASS\n";
}
