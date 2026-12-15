#include "UWorld.h"
#include "AActor.h"
#include "APostProcessVolume.h"
#include "../Physics/UPrimitiveComponent.h"
#include "../Mesh/UMeshComponent.h"
#include "../Render/FScene.h"
#include "../Render/FPrimitiveSceneProxy.h"
#include "../Script/UScriptComponent.h"
#include "../Script/UScriptSubsystem.h"
#include "../Script/UScriptWorldSubsystem.h"
#include "../Script/FLuaActorHandle.h"
#include "../Script/LuaInclude.h"
#include "../Framework/UAudioSubsystem.h"
#include "../Render/RenderingThread.h"
#include "../Threading/FTaskGraph.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <atomic>
#include <stdexcept>

namespace
{
    std::atomic<std::uint64_t> nextWorldId{1};
    std::atomic<std::uint64_t> liveWorldCount{0};
    void ReportLuaMutation(UScriptSubsystem* scripts,const char* message) noexcept {
        try { if(scripts) if(auto core=scripts->CoreState().lock()) { core->log(message); return; } } catch (...) {}
        std::fprintf(stderr,"%s\n",message);
    }
    struct DispatchScope
    {
        bool& active;
        explicit DispatchScope(bool& flag) : active(flag) { active = true; }
        ~DispatchScope() { active = false; }
    };
}

UWorld::UWorld() : RenderHistoryId(nextWorldId.fetch_add(1, std::memory_order_relaxed)) { RegisterScriptWorldSubsystem(); RegisterLuaWorld(*this); ++liveWorldCount; }
std::uint64_t UWorld::LiveWorldCount() { return liveWorldCount.load(std::memory_order_relaxed); }

UWorld::~UWorld() {
    --liveWorldCount;
    EndPlay();
    subsystemCollection_.Clear();
    for (AActor* actor : luaSpawnQueue_) if(actor) { UnregisterLuaActor(*actor); delete actor; }
    luaSpawnQueue_.clear();
    if (audio_) audio_->StopWorld(RenderHistoryId);
    if (scripts_) scripts_->ClearRequireWorld(RenderHistoryId);
    UnregisterLuaWorld(*this);
    SetRenderScene(nullptr);
    for (auto& subsystem : subsystems_) subsystem->Deinitialize();
    for (AActor* actor : scene_.Actors) if (actor) actor->world_ = nullptr;
    while (!endOfFrameUpdates_.empty()) ClearActorComponentEndOfFrameUpdate(endOfFrameUpdates_.back());
}

FLuaActorHandle UWorld::QueueLuaSpawn(AActor* actor)
{
    if (!actor) throw std::invalid_argument("invalid spawned actor");
    const auto handle = ReserveLuaActor(*actor);
    try { SetLuaReservedWorld(handle,*this); luaSpawnQueue_.push_back(actor); }
    catch (...) { UnregisterLuaActor(*actor); throw; }
    return handle;
}
void UWorld::QueueLuaDestroy(FLuaActorHandle handle)
{
    AActor* actor = FindLuaActor(handle);
    if (!actor) {
        auto cancel=[&](std::vector<AActor*>& queue) {
            for(auto& pendingActor:queue) if(pendingActor) {
                const auto pending=MakeLuaActorHandle(*pendingActor);
                if(pending.id==handle.id && pending.generation==handle.generation) { auto* cancelled=pendingActor; pendingActor=nullptr; UnregisterLuaActor(*cancelled); delete cancelled; return true; }
            }
            return false;
        };
        if(cancel(luaSpawnQueue_) || (activeLuaSpawns_ && cancel(*activeLuaSpawns_))) return;
        throw std::runtime_error("destroyed actor");
    }
    if (actor->GetWorld() != this) throw std::runtime_error("destroyed actor");
    luaDestroyQueue_.push_back(handle);
}
void UWorld::FlushLuaMutations()
{
    if (activeLuaSpawns_) return;
    std::vector<AActor*> spawns; spawns.swap(luaSpawnQueue_);
    activeLuaSpawns_=&spawns;
    struct ResetActive { std::vector<AActor*>*& active; ~ResetActive() { active=nullptr; } } reset{activeLuaSpawns_};
    std::vector<FLuaActorHandle> destroys; destroys.swap(luaDestroyQueue_);
    for (AActor*& slot : spawns) {
        AActor* actor=slot; slot=nullptr;
        if (!actor) continue;
        if (!playing_) { UnregisterLuaActor(*actor); delete actor; continue; }
        try { Spawn(actor); }
        catch (...) {
            ReportLuaMutation(scripts_,"[Lua World] deferred actor spawn failed");
            if (std::find(scene_.Actors.begin(), scene_.Actors.end(), actor) != scene_.Actors.end()) {
                try { Destroy(actor); } catch (...) { /* scene retains ownership */ }
            } else { UnregisterLuaActor(*actor); delete actor; }
        }
    }
    for (auto handle : destroys) {
        if (!playing_) break;
        if (auto* actor = FindLuaActor(handle); actor && actor->GetWorld() == this) { try { Destroy(actor); } catch (...) { ReportLuaMutation(scripts_,"[Lua World] deferred actor destruction failed"); } }
    }
}

void UWorld::MarkActorComponentForNeededEndOfFrameUpdate(UActorComponent* component)
{
    assert(IsInGameThread());
    if (!component || component->bRegisteredForEndOfFrameUpdate_) return;
    component->endOfFrameIndex_ = static_cast<int32_t>(endOfFrameUpdates_.size());
    endOfFrameUpdates_.push_back(component);
    component->registeredWorld_ = this;
    component->bRegisteredForEndOfFrameUpdate_ = true;
}

void UWorld::ClearActorComponentEndOfFrameUpdate(UActorComponent* component)
{
    if (!component) return;
    if (component->registeredWorld_ == this) {
        const auto index = static_cast<size_t>(component->endOfFrameIndex_);
        UActorComponent* moved = endOfFrameUpdates_.back();
        endOfFrameUpdates_[index] = moved;
        moved->endOfFrameIndex_ = static_cast<int32_t>(index);
        endOfFrameUpdates_.pop_back();
        component->registeredWorld_ = nullptr;
        component->endOfFrameIndex_ = -1;
        component->bRegisteredForEndOfFrameUpdate_ = false;
    }
    if (component->processingWorld_ == this) {
        (*processingEndOfFrameUpdates_)[static_cast<size_t>(component->processingIndex_)] = nullptr;
        component->processingWorld_ = nullptr;
        component->processingIndex_ = -1;
    }
}

void UWorld::SetRenderScene(FScene* scene)
{
    if (renderScene_ == scene) return;
    for (AActor* actor : scene_.Actors) if (actor)
        for (const auto& component : actor->Components())
            if (auto* primitive = dynamic_cast<UPrimitiveComponent*>(component.get()))
                if (renderScene_) renderScene_->RemovePrimitive(primitive);
    renderScene_ = scene;
    for (AActor* actor : scene_.Actors) if (actor)
        for (const auto& component : actor->Components())
            if (auto* primitive = dynamic_cast<UPrimitiveComponent*>(component.get()))
                if (renderScene_) {
                    renderScene_->AddPrimitive(primitive);
                    if (primitive->SceneProxy) primitive->UActorComponent::DoDeferredRenderUpdates();
                }
}

void UWorld::SendAllEndOfFrameUpdates()
{
    if (renderScene_) for (AActor* actor : scene_.Actors) if (actor)
        for (const auto& component : actor->Components())
            if (auto* mesh = dynamic_cast<UMeshComponent*>(component.get()))
                if (auto* proxy = static_cast<FMeshSceneProxy*>(mesh->SceneProxy))
                    if (!(mesh->GetRenderDirtyFlags() & RD_RenderState) && proxy->MaterialChanged(*mesh))
                        mesh->MarkRenderStateDirty();
    endOfFrameStats_ = {};
    auto processing = std::move(endOfFrameUpdates_);
    processingEndOfFrameUpdates_ = &processing;
    for (size_t i = 0; i < processing.size(); ++i) {
        UActorComponent* component = processing[i];
        component->registeredWorld_ = nullptr;
        component->endOfFrameIndex_ = -1;
        component->bRegisteredForEndOfFrameUpdate_ = false;
        component->processingWorld_ = this;
        component->processingIndex_ = static_cast<int32_t>(i);
        component->redirtiedDuringProcessing_ = RD_None;
        component->deferredUpdatePending_ = true;
    }
    const auto cleanup = [&] {
        for (auto* component : processing) if (component && component->processingWorld_ == this) {
            component->renderDirtyFlags_ |= component->redirtiedDuringProcessing_;
            component->redirtiedDuringProcessing_ = RD_None;
            component->deferredUpdatePending_ = false;
            component->processingWorld_ = nullptr;
            component->processingIndex_ = -1;
        }
        processingEndOfFrameUpdates_ = nullptr;
    };
    struct FProcessingGuard { const decltype(cleanup)& Cleanup; ~FProcessingGuard() { Cleanup(); } } guard{cleanup};
    for (size_t i = 0; i < processing.size(); ++i) {
        UActorComponent* component = processing[i];
        if (!component) continue;
        const uint8_t flags = component->GetRenderDirtyFlags();
        if (flags & RD_RenderState) ++endOfFrameStats_.renderStateUpdates;
        else if (flags & RD_Transform) ++endOfFrameStats_.transformUpdates;
        component->DoDeferredRenderUpdates();
        if (processing[i]) {
            component->processingWorld_ = nullptr;
            component->processingIndex_ = -1;
            processing[i] = nullptr;
        }
    }
}

void UWorld::RequireMutationAllowed() const
{
    if (dispatching_) throw std::logic_error("Cannot mutate world actors during lifecycle dispatch");
}

void UWorld::SetScriptSubsystem(UScriptSubsystem* subsystem)
{
    RequireMutationAllowed();
    if (playing_) throw std::logic_error("Cannot change script subsystem during Play");
    if (subsystem) {
        PrepareLuaActorBindings(subsystem->State()); PrepareLuaUIBindings(subsystem->State()); subsystem->SetWorldTokenResolver(LuaWorldToken); subsystem->SetGameThreadCheck(IsInGameThread);
        subsystem->Bindings().EnsureEngineWorldBinding("Engine.World", [](lua_State* state,int environment,std::uint64_t token) {
            lua_pushvalue(state,environment); PushLuaWorldBindings(state,token); lua_pop(state,1);
        });
        subsystem->SetInstanceBinder([](lua_State* s,lua_State* r,std::uint64_t w,std::uint64_t id,const std::filesystem::path& root,const std::string& context,const FLuaLogSink& sink) {
            PushLuaUIBindings(s,r,w,id,root,context,sink); PushLuaGameBindings(s,w,id,root);
        }, [](std::uint64_t id) { RemoveLuaGameBindings(id); RemoveLuaUIBindings(id); });
    }
    scripts_ = subsystem;
}

void UWorld::InitializeSubsystems(EWorldKind kind)
{
    worldKind_ = kind;
    RegisterLuaWorld(*this);
    if (scripts_ && kind != EWorldKind::Editor && !subsystemCollection_.IsInitialized()) scripts_->ResetTime();
    if (!subsystemCollection_.IsInitialized() && scripts_) scripts_->ClearScriptCache();
    subsystemCollection_.Initialize(kind);
}

void UWorld::RegisterPostProcessVolume(FPostProcessVolumeProperties* volume)
{
    assert(IsInGameThread());
    if (volume && std::find(postProcessVolumes_.begin(), postProcessVolumes_.end(), volume) == postProcessVolumes_.end())
        postProcessVolumes_.push_back(volume);
}

void UWorld::UnregisterPostProcessVolume(FPostProcessVolumeProperties* volume)
{
    assert(IsInGameThread());
    auto it = std::find(postProcessVolumes_.begin(), postProcessVolumes_.end(), volume);
    if (it != postProcessVolumes_.end()) postProcessVolumes_.erase(it);
}

void UWorld::Spawn(AActor* a)
{
    RequireMutationAllowed();
    if (a && (a == deletingActor_ || std::find(deferredDestroy_.begin(), deferredDestroy_.end(), a) != deferredDestroy_.end()))
        throw std::logic_error("Cannot spawn an actor pending destruction");
    if (!a || std::find(scene_.Actors.begin(), scene_.Actors.end(), a) != scene_.Actors.end()) return;
    size_t volumeCount = dynamic_cast<APostProcessVolume*>(a) ? 1 : 0;
    for (const auto& component : a->Components())
        if (dynamic_cast<UPostProcessComponent*>(component.get())) ++volumeCount;
    postProcessVolumes_.reserve(postProcessVolumes_.size() + volumeCount);
    scene_.Actors.push_back(a);
    a->world_ = this;
    try {
    if (auto* volume = dynamic_cast<APostProcessVolume*>(a)) RegisterPostProcessVolume(volume);
    for (const auto& component : a->Components())
        if (auto* volume = dynamic_cast<UPostProcessComponent*>(component.get())) RegisterPostProcessVolume(volume);
    if (renderScene_) for (const auto& component : a->Components())
        if (auto* primitive = dynamic_cast<UPrimitiveComponent*>(component.get())) {
            renderScene_->AddPrimitive(primitive);
            if (primitive->SceneProxy) primitive->UActorComponent::DoDeferredRenderUpdates();
        }
    if (a->RootComponent->GetRenderDirtyFlags()) MarkActorComponentForNeededEndOfFrameUpdate(a->RootComponent);
    for (const auto& component : a->Components())
        if (component->GetRenderDirtyFlags()) MarkActorComponentForNeededEndOfFrameUpdate(component.get());
    if (playing_) { DispatchScope scope(dispatching_); BeginActor(a); }
    if (pendingEndPlay_ && !ticking_) { pendingEndPlay_ = false; EndPlay(); }
    } catch (...) {
        if(HasLuaActorHandle(*a)) EndActor(a);
        if(renderScene_) for(const auto& component:a->Components()) if(auto* primitive=dynamic_cast<UPrimitiveComponent*>(component.get())) renderScene_->RemovePrimitive(primitive);
        if(auto* volume=dynamic_cast<APostProcessVolume*>(a)) UnregisterPostProcessVolume(volume);
        for(const auto& component:a->Components()) { if(auto* volume=dynamic_cast<UPostProcessComponent*>(component.get())) UnregisterPostProcessVolume(volume); ClearActorComponentEndOfFrameUpdate(component.get()); }
        scene_.Actors.erase(std::remove(scene_.Actors.begin(),scene_.Actors.end(),a),scene_.Actors.end()); a->world_=nullptr;
        throw;
    }
}

AActor* UWorld::ReleaseActor(AActor* actor)
{
    RequireMutationAllowed();
    if (playing_ || ticking_ || renderScene_) return nullptr;
    const auto found = std::find(scene_.Actors.begin(), scene_.Actors.end(), actor);
    if (found == scene_.Actors.end()) return nullptr;
    if (auto* volume = dynamic_cast<APostProcessVolume*>(actor)) UnregisterPostProcessVolume(volume);
    for (const auto& component : actor->Components()) {
        if (auto* volume = dynamic_cast<UPostProcessComponent*>(component.get())) UnregisterPostProcessVolume(volume);
        ClearActorComponentEndOfFrameUpdate(component.get());
    }
    scene_.Actors.erase(found); actor->world_ = nullptr;
    return actor;
}

bool UWorld::Destroy(AActor* actor)
{
    RequireMutationAllowed();
    const auto found = std::find(scene_.Actors.begin(), scene_.Actors.end(), actor);
    if (found == scene_.Actors.end()) return false;
    if (ticking_) deferredDestroy_.push_back(actor);
    if (playing_) {
        DispatchScope scope(dispatching_);
        if (HasLuaActorHandle(*actor)) EndActor(actor, true);
        else {
            // A subsystem may destroy a loaded actor before its BeginPlay.
            // Notify scripts with a valid temporary handle without dispatching
            // EndPlay for an actor that has not started.
            RegisterLuaActor(*actor);
            try { if (auto* scripts = GetSubsystem<UScriptWorldSubsystem>()) scripts->OnActorDestroyed(*actor); }
            catch (...) { UnregisterLuaActor(*actor); throw; }
            UnregisterLuaActor(*actor);
        }
    }
    if (renderScene_) for (const auto& component : actor->Components())
        if (auto* primitive = dynamic_cast<UPrimitiveComponent*>(component.get())) renderScene_->RemovePrimitive(primitive);
    if (auto* volume = dynamic_cast<APostProcessVolume*>(actor)) UnregisterPostProcessVolume(volume);
    for (const auto& component : actor->Components())
        if (auto* volume = dynamic_cast<UPostProcessComponent*>(component.get())) UnregisterPostProcessVolume(volume);
    scene_.Actors.erase(found);
    actor->world_ = nullptr;
    if (!ticking_) delete actor;
    if (pendingEndPlay_ && !ticking_) { pendingEndPlay_ = false; EndPlay(); }
    return true;
}

void UWorld::BeginActor(AActor* actor)
{
    RegisterLuaActor(*actor);
    for (const auto& component : actor->Components())
        if (auto* script = dynamic_cast<UScriptComponent*>(component.get())) script->ConfigureRuntime(scripts_);
    actor->DispatchBeginPlay(/*propagateFailure=*/false);
    actor->RegisterAllActorTickFunctions(true, true);
    if (auto* scripts = GetSubsystem<UScriptWorldSubsystem>()) scripts->OnActorSpawned(*actor);
}

void UWorld::EndActor(AActor* actor, bool destroyed) noexcept
{
    actor->RegisterAllActorTickFunctions(false, true);
    actor->DispatchEndPlay(/*propagateFailure=*/false);
    if (destroyed) if (auto* scripts = GetSubsystem<UScriptWorldSubsystem>()) {
        try { scripts->OnActorDestroyed(*actor); } catch (...) { /* isolate world teardown */ }
    }
    UnregisterLuaActor(*actor);
}

void UWorld::BeginPlay()
{
    if (playing_ || dispatching_ || ticking_) return;
    RegisterLuaWorld(*this);
    if (scripts_) scripts_->ResetTime();
    luaReloadPoll_=0.f;
    // Clear before world subsystems create Lua instances.
    if (!subsystemCollection_.IsInitialized() && scripts_) scripts_->ClearScriptCache();
    // Standalone worlds default to Game; an explicitly assigned kind survives EndPlay.
    subsystemCollection_.InitializeAgain();
    playing_ = true;
    {
        DispatchScope scope(startingSubsystems_);
        subsystemCollection_.BeginPlay();
    }
    {
        DispatchScope scope(dispatching_);
        for (AActor* a : scene_.Actors) if (!HasLuaActorHandle(*a)) BeginActor(a);
        if (!pendingEndPlay_) if (auto* scriptWorld = GetSubsystem<UScriptWorldSubsystem>()) scriptWorld->OnLevelLoaded();
    }
    if (pendingEndPlay_) { pendingEndPlay_ = false; EndPlay(); }
}

void UWorld::Tick(float dt)
{
    if (!playing_ || dispatching_ || ticking_) return;
    const bool framePaused = paused_ && !singleStepRequested_;
    singleStepRequested_ = false;
    ticking_ = true;
    physicsExecuted_ = false;
    tickParallelStats_.physicsStepMs = tickParallelStats_.duringPhysicsGameThreadMs = tickParallelStats_.physicsOverlapMs = 0;
    tickParallelStats_.anyThreadTicks = 0;
    try {
        if (!scriptCamera_) spectator_.Tick(camera_, input_, dt);
        const float worldDelta = dt * TimeDilation;
        if (scripts_) {
            scripts_->AdvanceTime(framePaused ? 0.f : worldDelta);
            if(IsPIE() && !framePaused && (luaReloadPoll_+=worldDelta)>=.25f) { luaReloadPoll_=0.f; scripts_->RefreshRequireWorld(RenderHistoryId); }
        }
        const ELevelTick tickType = framePaused ? LEVELTICK_PauseTick : LEVELTICK_All;
        SetupPhysicsTickFunctions(worldDelta);
        tickTaskManager_.StartFrame(worldDelta, tickType, framePaused);
        const auto afterCallback = [this] { FlushDeferredDestroy(); return !pendingEndPlay_; };
        for (ETickingGroup group : {TG_PrePhysics, TG_StartPhysics, TG_DuringPhysics, TG_EndPhysics, TG_PostPhysics}) {
            tickTaskManager_.RunTickGroup(group, afterCallback);
            if (!afterCallback()) { FinishTick(); return; }
        }
        if (!framePaused) timerManager_.Tick(worldDelta, afterCallback);
        if (!afterCallback()) { FinishTick(); return; }
        FTickableGameObject::TickObjects(this, tickType, framePaused, worldDelta, afterCallback);
        if (!afterCallback()) { FinishTick(); return; }
        tickTaskManager_.RunTickGroup(TG_PostUpdateWork, afterCallback);
        if (!framePaused && !pendingEndPlay_) subsystemCollection_.Tick(worldDelta);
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
    tickParallelStats_.anyThreadTicks = tickTaskManager_.AnyThreadTicks();
    tickParallelStats_.workerTasksExecuted += tickTaskManager_.WorkerTasks() + (physicsExecuted_ ? 1 : 0);
    using FClock = FTickTaskManager::FClock;
    const auto millis = [](FClock::duration value) { return std::chrono::duration<double, std::milli>(value).count(); };
    if (physicsExecuted_) tickParallelStats_.physicsStepMs = millis(physicsEnd_ - physicsStart_);
    for (const auto& interval : tickTaskManager_.DuringIntervals()) {
        tickParallelStats_.duringPhysicsGameThreadMs += millis(interval.second - interval.first);
        if (physicsExecuted_) {
            const auto begin = (std::max)(interval.first, physicsStart_);
            const auto end = (std::min)(interval.second, physicsEnd_);
            if (end > begin) tickParallelStats_.physicsOverlapMs += millis(end - begin);
        }
    }
    physicsStepTask_ = nullptr;
    physicsBodies_.clear();
    physicsContacts_.clear(); physicsActorHandles_.clear();
    FlushDeferredDestroy();
    ticking_ = false;
    if (playing_ && !pendingEndPlay_) {
        try { FlushLuaMutations(); } catch (...) { /* isolate script requests */ }
        if (auto* actor = FindLuaActor(followActor_); actor && actor->GetWorld() == this)
            camera_.eye = actor->GetActorLocation() + followOffset_;
    }
    if (pendingEndPlay_) { pendingEndPlay_ = false; EndPlay(); }
}

void UWorld::SetupPhysicsTickFunctions(float)
{
    StartPhysicsTickFunction.Target = this;
    StartPhysicsTickFunction.TickGroup = TG_StartPhysics;
    StartPhysicsTickFunction.bCanEverTick = true;
    StartPhysicsTickFunction.RegisterTickFunction(this);
    EndPhysicsTickFunction.Target = this;
    EndPhysicsTickFunction.TickGroup = TG_EndPhysics;
    EndPhysicsTickFunction.bCanEverTick = true;
    EndPhysicsTickFunction.RegisterTickFunction(this);
    EndPhysicsTickFunction.AddPrerequisite(&StartPhysicsTickFunction);
}

void UWorld::StartPhysics(float delta)
{
    physicsBodies_ = physics_.GatherBodies(scene_);
    physicsContacts_.clear(); physicsActorHandles_.clear();
    physicsActorHandles_.reserve(physicsBodies_.size());
    for (const auto& body : physicsBodies_) physicsActorHandles_.push_back(body.actor && HasLuaActorHandle(*body.actor) ? MakeLuaActorHandle(*body.actor) : FLuaActorHandle{});
    const auto params = physics_.StepParams();
    auto* bodies = &physicsBodies_;
    auto* start = &physicsStart_; auto* end = &physicsEnd_; auto* executed = &physicsExecuted_;
    auto* contacts = &physicsContacts_;
    physicsStepTask_ = tickTaskManager_.CreateFrameTask([bodies, contacts, delta, params, start, end, executed] {
        *start = FTickTaskManager::FClock::now();
        UPhysicsWorld::Step(*bodies, delta, params, contacts);
        *end = FTickTaskManager::FClock::now();
        *executed = true;
    }, &EndPhysicsTickFunction);
}
void UWorld::EndPhysics()
{
    if (physicsStepTask_) FTaskGraph::Get().WaitUntilTasksComplete({physicsStepTask_});
    physics_.ApplyResults(scene_, physicsBodies_);
    physicsBodies_.clear();
    const auto dispatch = [this](FLuaActorHandle targetHandle, FLuaActorHandle otherHandle) {
        auto* target = FindLuaActor(targetHandle); auto* other = FindLuaActor(otherHandle);
        if (!target || !other || target->GetWorld() != this || other->GetWorld() != this) return;
        std::vector<std::uint64_t> scripts;
        for (const auto& component : target->Components()) if (dynamic_cast<UScriptComponent*>(component.get())) scripts.push_back(component->RuntimeIdentity());
        for (auto id : scripts) {
            target = FindLuaActor(targetHandle); other = FindLuaActor(otherHandle);
            if (!target || !other || pendingEndPlay_ || target->GetWorld() != this || other->GetWorld() != this) return;
            for (const auto& component : target->Components()) if (component->RuntimeIdentity() == id) {
                if (auto* script = dynamic_cast<UScriptComponent*>(component.get())) script->OnHit(*other);
                break;
            }
        }
    };
    std::set<std::pair<std::uint64_t,std::uint64_t>> currentContacts;
    for (const auto& contact : physicsContacts_) {
        if (pendingEndPlay_) break;
        const auto first = physicsActorHandles_[contact.first], second = physicsActorHandles_[contact.second];
        if (!first.id || !second.id || !FindLuaActor(first) || !FindLuaActor(second)) continue;
        const auto pair=std::minmax(first.id,second.id); const std::pair<std::uint64_t,std::uint64_t> key{pair.first,pair.second};
        currentContacts.insert(key);
        if (!previousContacts_.count(key)) { dispatch(first, second); dispatch(second, first); }
    }
    previousContacts_.swap(currentContacts);
    physicsContacts_.clear(); physicsActorHandles_.clear();
}

void UWorld::EndPlay() noexcept
{
    if (!playing_) return;
    if (startingSubsystems_ || dispatching_ || ticking_) { pendingEndPlay_ = true; return; }
    playing_ = false;
    singleStepRequested_ = false;
    for (AActor* actor : luaSpawnQueue_) if(actor) { UnregisterLuaActor(*actor); delete actor; }
    luaSpawnQueue_.clear(); luaDestroyQueue_.clear(); pendingLuaLevel_.clear(); pendingLuaLevelRoot_.clear(); followActor_ = {}; scriptCamera_ = false; previousContacts_.clear();
    StartPhysicsTickFunction.UnRegisterTickFunction();
    EndPhysicsTickFunction.UnRegisterTickFunction();
    DispatchScope scope(dispatching_);
    for (AActor* a : scene_.Actors) EndActor(a);
    timerManager_.ClearAllTimers();
    subsystemCollection_.Clear();
    for (AActor* actor : luaSpawnQueue_) if(actor) { UnregisterLuaActor(*actor); delete actor; }
    luaSpawnQueue_.clear(); luaDestroyQueue_.clear();
    scriptCamera_ = false; followActor_ = {};
    if (audio_) audio_->StopWorld(RenderHistoryId);
    if (scripts_) scripts_->ClearRequireWorld(RenderHistoryId);
    UnregisterLuaWorld(*this);
}
