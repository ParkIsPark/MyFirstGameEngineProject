#include "UWorld.h"
#include "AActor.h"
#include "../Script/UScriptComponent.h"
#include "../Script/UScriptSubsystem.h"
#include <algorithm>
#include <stdexcept>

namespace
{
    struct DispatchScope
    {
        bool& active;
        explicit DispatchScope(bool& flag) : active(flag) { active = true; }
        ~DispatchScope() { active = false; }
    };
}

UWorld::~UWorld() { EndPlay(); for (auto& subsystem : subsystems_) subsystem->Deinitialize(); }

void UWorld::RequireMutationAllowed() const
{
    if (dispatching_) throw std::logic_error("Cannot mutate world actors during lifecycle dispatch");
}

void UWorld::SetScriptSubsystem(UScriptSubsystem* subsystem)
{
    RequireMutationAllowed();
    if (playing_) throw std::logic_error("Cannot change script subsystem during Play");
    scripts_ = subsystem;
}

void UWorld::Spawn(AActor* a)
{
    RequireMutationAllowed();
    if (a && (a == deletingActor_ || std::find(deferredDestroy_.begin(), deferredDestroy_.end(), a) != deferredDestroy_.end()))
        throw std::logic_error("Cannot spawn an actor pending destruction");
    if (!a || std::find(scene_.Actors.begin(), scene_.Actors.end(), a) != scene_.Actors.end()) return;
    scene_.Actors.push_back(a);
    a->world_ = this;
    if (playing_) { DispatchScope scope(dispatching_); BeginActor(a); }
}

bool UWorld::Destroy(AActor* actor)
{
    RequireMutationAllowed();
    const auto found = std::find(scene_.Actors.begin(), scene_.Actors.end(), actor);
    if (found == scene_.Actors.end()) return false;
    if (ticking_) deferredDestroy_.push_back(actor);
    if (playing_) { DispatchScope scope(dispatching_); EndActor(actor); }
    scene_.Actors.erase(found);
    actor->world_ = nullptr;
    if (!ticking_) delete actor;
    return true;
}

void UWorld::BeginActor(AActor* actor)
{
    for (const auto& component : actor->Components())
        if (auto* script = dynamic_cast<UScriptComponent*>(component.get())) script->ConfigureRuntime(scripts_);
    actor->DispatchBeginPlay(/*propagateFailure=*/false);
    actor->RegisterAllActorTickFunctions(true, true);
}

void UWorld::EndActor(AActor* actor) noexcept
{
    actor->RegisterAllActorTickFunctions(false, true);
    actor->DispatchEndPlay(/*propagateFailure=*/false);
}

void UWorld::BeginPlay()
{
    if (playing_ || dispatching_ || ticking_) return;
    if (scripts_) scripts_->ClearScriptCache();
    playing_ = true;
    DispatchScope scope(dispatching_);
    for (AActor* a : scene_.Actors) BeginActor(a);
}

void UWorld::Tick(float dt)
{
    if (!playing_ || dispatching_ || ticking_) return;
    ticking_ = true;
    try {
        spectator_.Tick(camera_, input_, dt);
        const float worldDelta = dt * TimeDilation;
        const ELevelTick tickType = paused_ ? LEVELTICK_PauseTick : LEVELTICK_All;
        SetupPhysicsTickFunctions(worldDelta);
        tickTaskManager_.StartFrame(worldDelta, tickType, paused_);
        const auto afterCallback = [this] { FlushDeferredDestroy(); return !pendingEndPlay_; };
        for (ETickingGroup group : {TG_PrePhysics, TG_StartPhysics, TG_DuringPhysics, TG_EndPhysics, TG_PostPhysics}) {
            tickTaskManager_.RunTickGroup(group, afterCallback);
            if (!afterCallback()) { FinishTick(); return; }
        }
        if (!paused_) timerManager_.Tick(worldDelta, afterCallback);
        if (!afterCallback()) { FinishTick(); return; }
        FTickableGameObject::TickObjects(this, tickType, paused_, worldDelta, afterCallback);
        if (!afterCallback()) { FinishTick(); return; }
        tickTaskManager_.RunTickGroup(TG_PostUpdateWork, afterCallback);
    } catch (...) { FinishTick(); throw; }
    FinishTick();
}

void UWorld::FlushDeferredDestroy() noexcept
{
    while (!deferredDestroy_.empty()) {
        AActor* actor = deferredDestroy_.back();
        deferredDestroy_.pop_back();
        deletingActor_ = actor;
        delete actor;
        deletingActor_ = nullptr;
    }
}

void UWorld::FinishTick() noexcept
{
    tickTaskManager_.EndFrame();
    FlushDeferredDestroy();
    ticking_ = false;
    if (pendingEndPlay_) { pendingEndPlay_ = false; EndPlay(); }
}

void UWorld::SetupPhysicsTickFunctions(float)
{
    StartPhysicsTickFunction.Target = this;
    StartPhysicsTickFunction.TickGroup = TG_StartPhysics;
    StartPhysicsTickFunction.bCanEverTick = true;
    StartPhysicsTickFunction.RegisterTickFunction(this);
}

void UWorld::EndPlay() noexcept
{
    if (!playing_ || dispatching_) return;
    if (ticking_) { pendingEndPlay_ = true; return; }
    playing_ = false;
    StartPhysicsTickFunction.UnRegisterTickFunction();
    DispatchScope scope(dispatching_);
    for (AActor* a : scene_.Actors) EndActor(a);
    timerManager_.ClearAllTimers();
}
