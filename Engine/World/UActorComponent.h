#pragma once
#include "../Core/EngineAPI.h"
#include <vector>
#include <utility>
#include <string>
#include <string_view>
#include <cstdint>
#include <atomic>
#include "TickFunction.h"

class AActor;
class FArchive;
class UWorld;
enum ERenderDirty : uint8_t { RD_None = 0, RD_RenderState = 1, RD_Transform = 2, RD_DynamicData = 4 };

// Non-spatial component state. Only actor adoption may change ownership.
class ENGINE_API UActorComponent
{
public:
    std::vector<std::pair<std::string, std::string>> unknownProps;
    std::vector<std::string> serializedFieldOrder;
    bool unknownTypePlaceholder = false;
    // Stable constructor-assigned identity, persisted as Subobject when nonempty.
    std::string defaultSubobjectName;
    virtual ~UActorComponent();
    void MarkRenderStateDirty();
    void MarkRenderTransformDirty();
    void MarkRenderDynamicDataDirty();
    uint8_t GetRenderDirtyFlags() const { return renderDirtyFlags_; }
    virtual void DoDeferredRenderUpdates();
    virtual std::string_view TypeName() const = 0;
    virtual void Serialize(FArchive& ar);
    virtual void BeginPlay() {}
    virtual void Tick(float) {}
    FActorComponentTickFunction PrimaryComponentTick;
    void RegisterComponentTickFunctions(bool bRegister);
    void SetupActorComponentTickFunction(FTickFunction* TickFunction);
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction);
    virtual void EndPlay() {}
    // Runtime resources may need End even after the serialized toggle is off.
    virtual bool RequiresEndPlay() const noexcept { return false; }

    AActor* GetOwner() const noexcept;
    bool IsEnabled() const noexcept;
    std::uint64_t RuntimeIdentity() const noexcept { return runtimeIdentity_; }
    void SetEnabled(bool enabled) noexcept;

protected:
    UActorComponent() = default;
    // Copies describe a fresh component; assignment keeps the destination owner.
    UActorComponent(const UActorComponent& other);
    UActorComponent& operator=(const UActorComponent& other)
    {
        unknownProps = other.unknownProps;
        serializedFieldOrder = other.serializedFieldOrder;
        enabled_ = other.enabled_.load();
        PrimaryComponentTick.TickGroup = other.PrimaryComponentTick.TickGroup;
        PrimaryComponentTick.TickInterval = other.PrimaryComponentTick.TickInterval;
        PrimaryComponentTick.bCanEverTick = other.PrimaryComponentTick.bCanEverTick;
        PrimaryComponentTick.bTickEvenWhenPaused = other.PrimaryComponentTick.bTickEvenWhenPaused;
        PrimaryComponentTick.bStartWithTickEnabled = other.PrimaryComponentTick.bStartWithTickEnabled;
        PrimaryComponentTick.bRunOnAnyThread = other.PrimaryComponentTick.bRunOnAnyThread;
        return *this;
    }
    // Preserve the existing physics constructors' owner hint until adoption.
    explicit UActorComponent(AActor* owner) : owner_(owner) {}

private:
    friend class AActor;
    friend class UWorld;
    static std::uint64_t NextRuntimeIdentity() noexcept;
    void MarkRenderDirty(uint8_t flags);
    AActor* owner_ = nullptr;
    const std::uint64_t runtimeIdentity_ = NextRuntimeIdentity();
    UWorld* registeredWorld_ = nullptr;
    UWorld* processingWorld_ = nullptr;
    int32_t endOfFrameIndex_ = -1;
    int32_t processingIndex_ = -1;
    bool bRegisteredForEndOfFrameUpdate_ = false;
    bool deferredUpdatePending_ = false;
    uint8_t redirtiedDuringProcessing_ = RD_None;
    uint8_t renderDirtyFlags_ = RD_None;
    std::atomic<bool> enabled_{true};
    bool nativeTickFailed_ = false;
};
