#pragma once
#include "../Core/EngineAPI.h"
#include "UScene.h"
#include "../Render/FRenderQuality.h"
#include "ACamera.h"
#include "../Input/FInputState.h"
#include "../Player/ASpectatorCamera.h"
#include "../Physics/UPhysicsWorld.h"
#include "FTickTaskManager.h"
#include "FTimerManager.h"
#include "UWorldSubsystem.h"
#include "../Framework/FWorldSubsystemCollection.h"
#include "../Script/FLuaActorHandle.h"
#include <memory>
#include <set>
#include <type_traits>
#include <vector>

class FWidgetApplication;
class FScene;
class AActor;
class UActorComponent;
class UScriptSubsystem;
class UAudioSubsystem;
struct FPostProcessVolumeProperties;
struct FEndOfFrameStats { int renderStateUpdates = 0; int transformUpdates = 0; };
struct FTickParallelStats {
    double physicsStepMs = 0, duringPhysicsGameThreadMs = 0, physicsOverlapMs = 0;
    unsigned anyThreadTicks = 0;
    std::uint64_t workerTasksExecuted = 0;
};

// ---------------------------------------------------------------------------
// UWorld (E4) — runtime scene container (Unreal UWorld analogue).
//
// Owns the scene (actors/lights/output), the active camera, and the physics
// world, and drives the actor lifecycle: BeginPlay() once, then Tick() every
// frame (physics step -> actor ticks), then EndPlay() at teardown. The Engine
// only spins the loop; all simulation responsibility lives here.
//
// WorldSetting() (an Engine hook) constructs a UWorld and Spawn()s the actors.
// ---------------------------------------------------------------------------
class ENGINE_API UWorld
{
public:
    UWorld();
    ~UWorld();
    static std::uint64_t LiveWorldCount();
    // Unlike an address, never reused by a replacement world.
    const std::uint64_t RenderHistoryId;
    void Spawn(AActor* a);     // add an actor (UScene takes ownership / deletes it)
    AActor* ReleaseActor(AActor* actor); // transfer ownership from an inactive world
    bool Destroy(AActor* actor);
    // Borrowed for subsequent Play sessions; may only change outside Play.
    void SetScriptSubsystem(UScriptSubsystem* subsystem);
    UScriptSubsystem* GetScriptSubsystem() const { return scripts_; }
    void SetAudioSubsystem(UAudioSubsystem* subsystem) { audio_ = subsystem; }
    UAudioSubsystem* GetAudioSubsystem() const { return audio_; }

    FWidgetApplication* WidgetApp() const { return widgetApp_; }
    void SetWidgetApp(FWidgetApplication* app) { widgetApp_=app; }
    void BeginPlay();          // dispatch BeginPlay() to every actor once
    void SetInput(const FInputState& input) { input_ = input; }
    const FInputState& GetInput() const { return input_; }
    FLuaActorHandle QueueLuaSpawn(AActor* actor);
    void QueueLuaDestroy(FLuaActorHandle actor);
    void QueueLuaLevel(std::filesystem::path path, std::filesystem::path root) { pendingLuaLevel_ = std::move(path); pendingLuaLevelRoot_ = std::move(root); }
    const std::filesystem::path& PendingLuaLevelRoot() const { return pendingLuaLevelRoot_; }
    std::filesystem::path TakeLuaLevel() { auto path=std::move(pendingLuaLevel_); pendingLuaLevel_.clear(); return path; }
    void FollowLuaActor(FLuaActorHandle actor, glm::vec3 offset) { followActor_ = actor; followOffset_ = offset; }
    void UseScriptCamera() noexcept { scriptCamera_ = true; }
    void Tick(float dt);       // physics.Tick(dt) -> each actor->Tick(dt)
    void EndPlay() noexcept;   // dispatch EndPlay() to every actor
    void InitializeSubsystems(EWorldKind kind);
    bool IsPIE() const noexcept { return worldKind_ == EWorldKind::PIE; }

    void SetRenderScene(FScene* scene);
    FScene* GetRenderScene() const { return renderScene_; }
    UScene&        GetScene()   { return scene_; }
    const UScene&  GetScene() const { return scene_; }
    ACamera&       GetCamera()  { return camera_; }
    const ACamera& GetCamera() const { return camera_; }
    UPhysicsWorld& GetPhysics() { return physics_; }
    FTickTaskManager& GetTickTaskManager() { return tickTaskManager_; }
    FTimerManager& GetTimerManager() { return timerManager_; }
    void MarkActorComponentForNeededEndOfFrameUpdate(UActorComponent* component);
    void ClearActorComponentEndOfFrameUpdate(UActorComponent* component);
    void SendAllEndOfFrameUpdates();
    const FEndOfFrameStats& LastEndOfFrameStats() const { return endOfFrameStats_; }
    FStartPhysicsTickFunction StartPhysicsTickFunction;
    FEndPhysicsTickFunction EndPhysicsTickFunction;
    void SetupPhysicsTickFunctions(float DeltaSeconds);
    void StartPhysics(float DeltaSeconds);
    void EndPhysics();
    const FTickParallelStats& TickParallelStats() const { return tickParallelStats_; }
    void SetPaused(bool paused) { paused_ = paused; if (!paused) singleStepRequested_ = false; }
    bool IsPaused() const { return paused_; }
    void RequestSingleStep() { if (paused_) singleStepRequested_ = true; }
    float TimeDilation = 1.f;
    FPostProcessSettings PostProcessSettings;
    FPostProcessSettings ResolvePostProcessSettings(const glm::vec3& eye, float projectExposure) const;
    const std::vector<FPostProcessVolumeProperties*>& PostProcessVolumes() const { return postProcessVolumes_; }
    void RegisterPostProcessVolume(FPostProcessVolumeProperties* volume);
    void UnregisterPostProcessVolume(FPostProcessVolumeProperties* volume);
    template<class T> T* GetSubsystem() const {
        for (const auto& subsystem : subsystemCollection_.Instances()) if (auto* result = dynamic_cast<T*>(subsystem.get())) return result;
        for (const auto& subsystem : subsystems_) if (auto* result = dynamic_cast<T*>(subsystem.get())) return result;
        return nullptr;
    }
    template<class T> T* AddSubsystem() {
        static_assert(std::is_base_of_v<UWorldSubsystem, T>, "T must be a world subsystem");
        if (auto* existing = GetSubsystem<T>()) return existing;
        auto subsystem = std::make_unique<T>();
        T* result = subsystem.get();
        subsystem->Initialize(*this);
        subsystems_.push_back(std::move(subsystem));
        return result;
    }

private:
    void BeginActor(AActor* actor);
    void EndActor(AActor* actor, bool destroyed = false) noexcept;
    void FlushDeferredDestroy() noexcept;
    void FinishTick() noexcept;
    void FlushLuaMutations();
    void RequireMutationAllowed() const;
    FWidgetApplication* widgetApp_ = nullptr;
    UScriptSubsystem* scripts_ = nullptr;
    UAudioSubsystem* audio_ = nullptr;
    bool playing_ = false;
    bool dispatching_ = false;
    bool startingSubsystems_ = false;
    bool ticking_ = false;
    bool pendingEndPlay_ = false;
    bool paused_ = false;
    bool singleStepRequested_ = false;
    bool scriptCamera_ = false;
    FScene* renderScene_ = nullptr;
    UScene        scene_;
    ACamera       camera_;
    FInputState input_;
    std::vector<AActor*> luaSpawnQueue_;
    std::vector<AActor*>* activeLuaSpawns_ = nullptr;
    std::vector<FLuaActorHandle> luaDestroyQueue_;
    std::filesystem::path pendingLuaLevel_;
    std::filesystem::path pendingLuaLevelRoot_;
    FLuaActorHandle followActor_{};
    glm::vec3 followOffset_{};
    ASpectatorCamera spectator_;
    UPhysicsWorld physics_;
    std::vector<FPhysicsBodyState> physicsBodies_;
    std::vector<FPhysicsContact> physicsContacts_;
    std::vector<FLuaActorHandle> physicsActorHandles_;
    std::set<std::pair<std::uint64_t,std::uint64_t>> previousContacts_;
    FTask* physicsStepTask_ = nullptr;
    FTickTaskManager::FClock::time_point physicsStart_, physicsEnd_;
    bool physicsExecuted_ = false;
    FTickParallelStats tickParallelStats_;
    FTickTaskManager tickTaskManager_;
    FTimerManager timerManager_;
    std::vector<FPostProcessVolumeProperties*> postProcessVolumes_;
    std::vector<AActor*> deferredDestroy_;
    AActor* deletingActor_ = nullptr;
    std::vector<std::unique_ptr<UWorldSubsystem>> subsystems_;
    float luaReloadPoll_ = 0.f;
    EWorldKind worldKind_ = EWorldKind::Game;
    FWorldSubsystemCollection subsystemCollection_{*this};
    std::vector<UActorComponent*> endOfFrameUpdates_;
    std::vector<UActorComponent*>* processingEndOfFrameUpdates_ = nullptr;
    FEndOfFrameStats endOfFrameStats_;
};
