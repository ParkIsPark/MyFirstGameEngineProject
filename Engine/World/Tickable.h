#pragma once
#include "../Core/EngineAPI.h"
#include "TickFunction.h"
#include <functional>

enum class ETickableTickType { Conditional, Always, Never };
class FTickableObjectBase {
public:
    virtual ~FTickableObjectBase();
    virtual void Tick(float DeltaTime) = 0;
    virtual bool IsTickable() const { return true; }
    virtual ETickableTickType GetTickableTickType() const { return ETickableTickType::Conditional; }
};
class ENGINE_API FTickableGameObject : public FTickableObjectBase {
public:
    FTickableGameObject();
    ~FTickableGameObject() override;
    FTickableGameObject(const FTickableGameObject&) = delete;
    FTickableGameObject& operator=(const FTickableGameObject&) = delete;
    virtual bool IsTickableWhenPaused() const { return false; }
    virtual bool IsTickableInEditor() const { return false; }
    virtual UWorld* GetTickableGameObjectWorld() const { return nullptr; }
    static void TickObjects(UWorld* World, ELevelTick TickType, bool bIsPaused, float DeltaSeconds, const std::function<bool()>& AfterTick = {});
};
