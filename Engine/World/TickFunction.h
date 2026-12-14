#pragma once
#include "../Core/EngineAPI.h"

#include <cstdint>
#include <atomic>
#include <vector>

class UWorld;
class AActor;
class UActorComponent;
class FTickTaskManager;
class FTask;

enum ETickingGroup : uint8_t { TG_PrePhysics, TG_StartPhysics, TG_DuringPhysics, TG_EndPhysics, TG_PostPhysics, TG_PostUpdateWork, TG_MAX };
enum ELevelTick { LEVELTICK_TimeOnly, LEVELTICK_ViewportsOnly, LEVELTICK_All, LEVELTICK_PauseTick };

struct ENGINE_API FTickFunction {
    FTickFunction() = default;
    FTickFunction(const FTickFunction&) = delete;
    FTickFunction& operator=(const FTickFunction&) = delete;
    ETickingGroup TickGroup = TG_PrePhysics;
    float TickInterval = 0.f;
    bool bCanEverTick = false;
    bool bTickEvenWhenPaused = false;
    bool bStartWithTickEnabled = true;
    bool bRunOnAnyThread = false;
    virtual ~FTickFunction();
    virtual void ExecuteTick(float DeltaTime, ELevelTick TickType) = 0;
    void RegisterTickFunction(UWorld* World);
    void UnRegisterTickFunction();
    bool IsTickFunctionRegistered() const;
    void SetTickFunctionEnable(bool bEnabled);
    bool IsTickFunctionEnabled() const;
    void AddPrerequisite(FTickFunction* other);
    void RemovePrerequisite(FTickFunction* other);

private:
    friend class FTickTaskManager;
    FTickTaskManager* Manager = nullptr;
    float AccumulatedTime = 0.f;
    std::atomic<bool> bEnabled{true};
    std::vector<FTickFunction*> Prerequisites;
    std::vector<FTickFunction*> Dependents;
    uint64_t visitedFrame = 0;
    uint64_t queuedFrame = 0;
    ETickingGroup ActualTickGroup = TG_PrePhysics;
    FTask* FrameTask = nullptr;
};

struct FActorTickFunction : FTickFunction { AActor* Target = nullptr; void ExecuteTick(float, ELevelTick) override; };
struct FActorComponentTickFunction : FTickFunction { UActorComponent* Target = nullptr; void ExecuteTick(float, ELevelTick) override; };
struct FStartPhysicsTickFunction : FTickFunction { UWorld* Target = nullptr; void ExecuteTick(float, ELevelTick) override; };
struct FEndPhysicsTickFunction : FTickFunction { UWorld* Target = nullptr; void ExecuteTick(float, ELevelTick) override; };
