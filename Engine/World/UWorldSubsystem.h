#pragma once
#include "../Core/EngineAPI.h"
#include "Tickable.h"
class ENGINE_API UWorldSubsystem {
public:
    virtual ~UWorldSubsystem();
    virtual void Initialize(UWorld& World);
    virtual void Deinitialize();
    UWorld* GetWorld() const;
private:
    UWorld* World = nullptr;
};
class ENGINE_API UTickableWorldSubsystem : public UWorldSubsystem, public FTickableGameObject {
public:
    UWorld* GetTickableGameObjectWorld() const override { return GetWorld(); }
    ETickableTickType GetTickableTickType() const override { return GetWorld() ? ETickableTickType::Conditional : ETickableTickType::Never; }
};
