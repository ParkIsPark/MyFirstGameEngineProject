#include "UActorComponent.h"
#include "FArchive.h"
#include "AActor.h"
#include "UWorld.h"
#include "../Render/RenderingThread.h"
#include <cassert>

std::uint64_t UActorComponent::NextRuntimeIdentity() noexcept {
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

UActorComponent::~UActorComponent()
{
    if (registeredWorld_) registeredWorld_->ClearActorComponentEndOfFrameUpdate(this);
    if (processingWorld_) processingWorld_->ClearActorComponentEndOfFrameUpdate(this);
}

void UActorComponent::MarkRenderDirty(uint8_t flags)
{
    if (deferredUpdatePending_) redirtiedDuringProcessing_ |= flags;
    else renderDirtyFlags_ |= flags;
    if (owner_ && owner_->GetWorld()) owner_->GetWorld()->MarkActorComponentForNeededEndOfFrameUpdate(this);
}
void UActorComponent::MarkRenderStateDirty() { assert(IsInGameThread()); MarkRenderDirty(RD_RenderState); }
void UActorComponent::MarkRenderTransformDirty() { assert(IsInGameThread()); MarkRenderDirty(RD_Transform); }
void UActorComponent::MarkRenderDynamicDataDirty() { MarkRenderDirty(RD_DynamicData); }
void UActorComponent::DoDeferredRenderUpdates()
{
    renderDirtyFlags_ = redirtiedDuringProcessing_;
    redirtiedDuringProcessing_ = RD_None;
    deferredUpdatePending_ = false;
}

UActorComponent::UActorComponent(const UActorComponent& other) : enabled_(other.enabled_.load())
{
    *this = other;
}

void UActorComponent::SetupActorComponentTickFunction(FTickFunction* function)
{
    if (function == &PrimaryComponentTick) PrimaryComponentTick.Target = this;
}

void UActorComponent::RegisterComponentTickFunctions(bool bRegister)
{
    if (!bRegister) { PrimaryComponentTick.UnRegisterTickFunction(); return; }
    SetupActorComponentTickFunction(&PrimaryComponentTick);
    if (owner_) PrimaryComponentTick.RegisterTickFunction(owner_->GetWorld());
}

void UActorComponent::TickComponent(float delta, ELevelTick, FActorComponentTickFunction*) { Tick(delta); }

AActor* UActorComponent::GetOwner() const noexcept { return owner_; }
bool UActorComponent::IsEnabled() const noexcept { return enabled_; }
void UActorComponent::SetEnabled(bool enabled) noexcept { enabled_ = enabled; }

void UActorComponent::Serialize(FArchive& ar)
{
    bool enabled = enabled_;
    ar.Field("Enabled", enabled);
    if (ar.IsLoading()) enabled_ = enabled;
}
