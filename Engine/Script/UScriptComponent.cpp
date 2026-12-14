#include "UScriptComponent.h"

#include "FScriptPath.h"
#include "FArchive.h"
#include "UScriptSubsystem.h"
#include "FLuaActorHandle.h"
#include "../World/AActor.h"
#include "../World/UWorld.h"

UScriptComponent::UScriptComponent() { PrimaryComponentTick.bCanEverTick = true; }
UScriptComponent::~UScriptComponent() { EndPlay(); }
UScriptComponent::UScriptComponent(const UScriptComponent& other)
    : UActorComponent(other), scriptPath_(other.scriptPath_), properties_(other.properties_) {}

void UScriptComponent::ConfigureRuntime(UScriptSubsystem* subsystem) noexcept
{
    subsystem_ = subsystem;
}

void UScriptComponent::BeginPlay() noexcept
{
    if (!subsystem_ || attempted_ || callbackActive_ || !IsEnabled() || scriptPath_.empty()) return;
    attempted_ = true;
    callbackActive_ = true;
    try
    {
        auto* actor = GetOwner();
        size_t index = 0;
        if (actor)
            for (const auto& component : actor->Components())
            {
                if (component.get() == this) break;
                ++index;
            }
        if (!actor) { callbackActive_ = false; return; }
        const auto handle = MakeLuaActorHandle(*actor);
        instance_ = subsystem_->CreateScriptInstance(scriptPath_,
            "Actor=\"" + (actor ? actor->name : "(unowned)") +
            "\" Component=ScriptComponent[" + std::to_string(index) + "]",
            [handle](lua_State* state) { PushLuaActorHandle(state, handle); }, actor->GetWorld()->RenderHistoryId, properties_);
        if (instance_ && !stopRequested_ && instance_->BeginPlay()) begun_ = true;
        else instance_.reset();
    }
    catch (...) { instance_.reset(); }
    callbackActive_ = false;
    if (stopRequested_) EndPlay();
}

void UScriptComponent::Tick(float deltaSeconds) noexcept
{
    if (!begun_ || !instance_ || callbackActive_) return;
    callbackActive_ = true;
    bool success = true;
    if (tickFailed_) instance_->AdvanceTimers(deltaSeconds); else success = instance_->Tick(deltaSeconds);
    callbackActive_ = false;
    if (!success) tickFailed_ = true;
    if (stopRequested_) EndPlay();
}

void UScriptComponent::EndPlay() noexcept
{
    if (callbackActive_) { stopRequested_ = true; return; }
    // The handle must survive reentrant Stop from a callback's native sink.
    const bool end = begun_;
    begun_ = false;
    callbackActive_ = true;
    if (end && instance_) instance_->EndPlay();
    callbackActive_ = false;
    instance_.reset();
    attempted_ = false;
    tickFailed_ = false;
    subsystem_ = nullptr;
    stopRequested_ = false;
}

void UScriptComponent::OnHit(AActor& other) noexcept
{
    if (!begun_ || !instance_ || callbackActive_ || !HasLuaActorHandle(other)) return;
    callbackActive_ = true;
    try {
        const auto handle = MakeLuaActorHandle(other);
        instance_->OnHit([handle](lua_State* state) { PushLuaActorHandle(state, handle); });
    } catch (...) { /* isolate collision callbacks */ }
    callbackActive_ = false;
    if (stopRequested_) EndPlay();
}

// Preserve registration for consumers that directly link this concrete type
// and query FComponentFactory before loading any world.
REGISTER_COMPONENT("ScriptComponent", UScriptComponent)

void RegisterScriptComponentType()
{
    static const bool registered = [] {
        FComponentFactory::Register("ScriptComponent", []() -> UActorComponent* {
            return new UScriptComponent();
        });
        return true;
    }();
    (void)registered;
}

void UScriptComponent::SetScriptPath(std::filesystem::path projectRelativePath)
{
    const std::filesystem::path normalized = NormalizeScriptProjectPath(projectRelativePath);
    if (normalized != scriptPath_) { properties_.clear(); propertiesAttempted_ = false; propertiesValid_ = false; }
    scriptPath_ = normalized;
}

void UScriptComponent::ClearScriptPath() noexcept
{
    scriptPath_.clear();
    properties_.clear(); propertiesAttempted_ = false; propertiesValid_ = false;
}

bool UScriptComponent::RefreshEditorProperties(UScriptSubsystem& subsystem)
{
    if (propertiesAttempted_) return propertiesValid_;
    propertiesAttempted_ = true; if(scriptPath_.empty()) return propertiesValid_=true;
    FLuaProperties defaults; try { if(!subsystem.InspectProperties(scriptPath_,defaults)) return false; } catch (...) { return false; }
    for(auto& entry:defaults) { auto saved=properties_.find(entry.first); if(saved!=properties_.end() && saved->second.index()==entry.second.index()) entry.second=saved->second; }
    properties_=std::move(defaults); return propertiesValid_=true;
}

void UScriptComponent::Serialize(FArchive& ar)
{
    const bool priorEnabled = IsEnabled();
    UActorComponent::Serialize(ar);
    if (!ar.IsLoading())
    {
        if (!scriptPath_.empty())
        {
            std::string serialized = scriptPath_.generic_string();
            ar.Field("Script", serialized);
        }
        if (!properties_.empty()) { auto encoded=EncodeLuaProperties(properties_); ar.Field("Properties",encoded); }
        return;
    }

    if (!ar.HasField("Script"))
    {
        ClearScriptPath();
        return;
    }

    std::string serialized;
    ar.Field("Script", serialized);
    try { SetScriptPath(serialized); } // validates before replacing the prior path
    catch (...)
    {
        SetEnabled(priorEnabled);
        throw;
    }
    std::string encoded; ar.Field("Properties",encoded); properties_=DecodeLuaProperties(encoded); propertiesAttempted_=false; propertiesValid_=false;
}
