#include "UScriptComponent.h"

#include "FScriptPath.h"
#include "FArchive.h"
#include "UScriptSubsystem.h"
#include "FLuaActorHandle.h"
#include "../World/AActor.h"
#include "../World/UWorld.h"
#include <algorithm>
#include <cstdio>

UScriptComponent::UScriptComponent() { PrimaryComponentTick.bCanEverTick = true; }
UScriptComponent::~UScriptComponent() { EndPlay(); }
UScriptComponent::UScriptComponent(const UScriptComponent& other)
    : UActorComponent(other), scriptPath_(other.scriptPath_), properties_(other.properties_), propertyDefaults_(other.propertyDefaults_), propertiesValid_(other.propertiesValid_) {}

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
        requireEpoch_=subsystem_->RequireEpoch(actor->GetWorld()->RenderHistoryId);
        if (instance_ && !stopRequested_ && instance_->BeginPlay()) begun_ = true;
        else { auto failed=instance_ ? instance_->Asset() : subsystem_->CachedScriptAsset(scriptPath_); if(failed) { failedReloadHash_=failed->contentHash; failedReloadEpoch_=requireEpoch_; } instance_.reset(); }
    }
    catch (...) { instance_.reset(); }
    callbackActive_ = false;
    if (stopRequested_) EndPlay();
}

void UScriptComponent::Tick(float deltaSeconds) noexcept
{
    if (!subsystem_ || !attempted_ || callbackActive_) return;
    callbackActive_ = true;
    if (GetOwner() && GetOwner()->GetWorld() && GetOwner()->GetWorld()->IsPIE()) {
        reloadPoll_ += deltaSeconds; if (reloadPoll_ >= .25f) { reloadPoll_=0; TryHotReload(); }
    }
    if (!instance_ || stopRequested_) { callbackActive_=false; if (stopRequested_) EndPlay(); return; }
    bool success = true;
    if (tickFailed_) instance_->AdvanceTimers(deltaSeconds); else success = instance_->Tick(deltaSeconds);
    callbackActive_ = false;
    if (!success) tickFailed_ = true;
    if (stopRequested_) EndPlay();
}

void UScriptComponent::TryHotReload() noexcept
{
    try {
        auto* actor=GetOwner(); if(!subsystem_ || !actor) return;
        const auto epoch=subsystem_->RequireEpoch(actor->GetWorld()->RenderHistoryId);
        auto asset=subsystem_->RefreshScriptAsset(scriptPath_);
        if(!asset || (instance_ && asset==instance_->Asset() && epoch==requireEpoch_) || (asset->contentHash==failedReloadHash_ && epoch==failedReloadEpoch_)) return;
        size_t index=0; for(const auto& component:actor->Components()) { if(component.get()==this) break; ++index; }
        const auto handle=MakeLuaActorHandle(*actor);
        auto replacement=subsystem_->CreateScriptInstance(scriptPath_,"Actor=\""+actor->name+"\" Component=ScriptComponent["+std::to_string(index)+"]",
            [handle](lua_State* state) { PushLuaActorHandle(state,handle); },actor->GetWorld()->RenderHistoryId,properties_);
        if(!replacement) { failedReloadHash_=asset->contentHash; failedReloadEpoch_=epoch; return; }
        if(instance_ && begun_) instance_->EndPlay(); instance_.reset();
        instance_=std::move(replacement); tickFailed_=false; failedReloadHash_=0; requireEpoch_=epoch;
        begun_=!stopRequested_ && instance_->BeginPlay(); if(!begun_) { failedReloadHash_=asset->contentHash; failedReloadEpoch_=epoch; instance_.reset(); }
    } catch (...) { /* preserve the running instance after native failures */ }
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
    tickFailed_ = false; failedReloadHash_ = 0; requireEpoch_=0; failedReloadEpoch_=0; reloadPoll_ = 0;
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
    if (normalized != scriptPath_) { properties_.clear(); propertyDefaults_.clear(); propertiesAttempted_ = false; propertiesValid_ = false; attemptedRevision_={}; }
    scriptPath_ = normalized;
}

void UScriptComponent::ClearScriptPath() noexcept
{
    scriptPath_.clear();
    properties_.clear(); propertyDefaults_.clear(); propertiesAttempted_ = false; propertiesValid_ = false; attemptedRevision_={};
}

bool UScriptComponent::RefreshEditorProperties(UScriptSubsystem& subsystem)
{
    if(scriptPath_.empty()) { propertiesAttempted_=true; return propertiesValid_=true; }
    FLuaSourceRevision revision{};
    if(!subsystem.ProbeScriptRevision(scriptPath_,revision)) return propertiesAttempted_ && propertiesValid_;
    const auto epoch=subsystem.ProbeInspectionModules();
    if(propertiesAttempted_ && attemptedRevision_==revision && attemptedInspectionEpoch_==epoch) return propertiesValid_;
    propertiesAttempted_=true; attemptedRevision_=revision; attemptedInspectionEpoch_=epoch; FLuaProperties defaults;
    try { if(!subsystem.InspectProperties(scriptPath_,defaults)) return propertiesValid_; } catch (...) { return propertiesValid_; }
    propertyDefaults_=std::move(defaults); return propertiesValid_=true;
}

void UScriptComponent::Serialize(FArchive& ar)
{
    const bool priorEnabled = IsEnabled();
    UActorComponent::Serialize(ar);
    if (!ar.IsLoading())
    {
        if (!scriptPath_.empty())
        {
            std::string serialized = scriptPath_.generic_u8string();
            const bool needsUtf8 = std::any_of(serialized.begin(), serialized.end(), [](unsigned char ch) { return ch >= 0x80; });
            ar.Field(needsUtf8 ? "ScriptUtf8" : "Script", serialized);
        }
        if (!properties_.empty()) { auto encoded=EncodeLuaProperties(properties_); ar.Field("Properties",encoded); }
        return;
    }

    const bool utf8 = ar.HasField("ScriptUtf8");
    if (!utf8 && !ar.HasField("Script")) ClearScriptPath();
    else {
        std::string serialized;
        ar.Field(utf8 ? "ScriptUtf8" : "Script", serialized);
        try { SetScriptPath(utf8 ? std::filesystem::u8path(serialized) : std::filesystem::path(serialized)); }
        catch (...) { SetEnabled(priorEnabled); throw; }
    }
    std::string encoded; ar.Field("Properties",encoded); try { properties_=DecodeLuaProperties(encoded); } catch(const std::exception& e) { std::fprintf(stderr,"[Lua Properties] ignored malformed properties: %s\n",e.what()); properties_.clear(); } propertiesAttempted_=false; propertiesValid_=false; attemptedRevision_={};
}
