#pragma once
#include "Tickable.h"
class UWorldSubsystem {
public:
    virtual ~UWorldSubsystem();
    virtual void Initialize(UWorld& World);
    virtual void Deinitialize();
    UWorld* GetWorld() const;
private:
    UWorld* World = nullptr;
};
class UTickableWorldSubsystem : public UWorldSubsystem, public FTickableGameObject {
public:
    UWorld* GetTickableGameObjectWorld() const override { return GetWorld(); }
    ETickableTickType GetTickableTickType() const override { return GetWorld() ? ETickableTickType::Conditional : ETickableTickType::Never; }
};
