#include "UActorComponent.h"
#include "FArchive.h"
#include "AActor.h"

UActorComponent::UActorComponent(const UActorComponent& other) : enabled_(other.enabled_)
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
