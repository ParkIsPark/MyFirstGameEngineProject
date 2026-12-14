#pragma once
#include "../Core/EngineAPI.h"
#include "Tickable.h"
enum class EWorldKind { Editor, PIE, Game };
class FWorldSubsystemCollection;
class ENGINE_API UWorldSubsystem {
public:
    virtual ~UWorldSubsystem();
    virtual bool ShouldCreateSubsystem(EWorldKind kind) const { return kind != EWorldKind::Editor; }
    virtual void Initialize(UWorld& World);
    virtual void Deinitialize();
    virtual void OnWorldBeginPlay() {}
    UWorld* GetWorld() const;
private:
    friend class FWorldSubsystemCollection;
    UWorld* World = nullptr;
};
class ENGINE_API UTickableWorldSubsystem : public UWorldSubsystem, public FTickableGameObject {
public:
    UWorld* GetTickableGameObjectWorld() const override { return GetWorld(); }
    ETickableTickType GetTickableTickType() const override { return !collectionManaged_ && GetWorld() ? ETickableTickType::Conditional : ETickableTickType::Never; }
private:
    friend class FWorldSubsystemCollection;
    friend class FTickableGameObject;
    bool collectionManaged_ = false;
};
