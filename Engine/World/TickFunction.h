#pragma once

#include <cstdint>

class UWorld;
class AActor;
class UActorComponent;
class FTickTaskManager;

enum ETickingGroup : uint8_t { TG_PrePhysics, TG_StartPhysics, TG_DuringPhysics, TG_EndPhysics, TG_PostPhysics, TG_PostUpdateWork, TG_MAX };
enum ELevelTick { LEVELTICK_TimeOnly, LEVELTICK_ViewportsOnly, LEVELTICK_All, LEVELTICK_PauseTick };

struct FTickFunction {
    FTickFunction() = default;
    FTickFunction(const FTickFunction&) = delete;
    FTickFunction& operator=(const FTickFunction&) = delete;
    ETickingGroup TickGroup = TG_PrePhysics;
    float TickInterval = 0.f;
    bool bCanEverTick = false;
    bool bTickEvenWhenPaused = false;
    bool bStartWithTickEnabled = true;
    virtual ~FTickFunction();
    virtual void ExecuteTick(float DeltaTime, ELevelTick TickType) = 0;
    void RegisterTickFunction(UWorld* World);
    void UnRegisterTickFunction();
    bool IsTickFunctionRegistered() const;
    void SetTickFunctionEnable(bool bEnabled);
    bool IsTickFunctionEnabled() const;

private:
    friend class FTickTaskManager;
    FTickTaskManager* Manager = nullptr;
    float AccumulatedTime = 0.f;
    bool bEnabled = true;
};

struct FActorTickFunction : FTickFunction { AActor* Target = nullptr; void ExecuteTick(float, ELevelTick) override; };
struct FActorComponentTickFunction : FTickFunction { UActorComponent* Target = nullptr; void ExecuteTick(float, ELevelTick) override; };
struct FStartPhysicsTickFunction : FTickFunction { UWorld* Target = nullptr; void ExecuteTick(float, ELevelTick) override; };
