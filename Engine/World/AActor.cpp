#include "AActor.h"
#include "../Physics/UPrimitiveComponent.h"
#include "../Mesh/UMeshComponent.h"
#include "FArchive.h"
#include "UWorld.h"
#include "../Script/UScriptComponent.h"
#include <algorithm>
#include <stdexcept>
#include <exception>
#include <iostream>

REGISTER_ACTOR("Actor", AActor)

namespace
{
    // Called inside each individual catch, before another callback can fail.
    // No allocating aggregate is needed, and reporting cannot abort dispatch.
    void ReportNativeFailure(const AActor& actor, const UActorComponent* component, const char* phase) noexcept
    {
        try
        {
            std::cerr << "Native [" << actor.name << "] [";
            if (component) std::cerr << component->TypeName();
            else std::cerr << "Actor";
            std::cerr << "] " << phase << ": ";
            try { throw; }
            catch (const std::exception& error) { std::cerr << error.what() << '\n'; }
            catch (...) { std::cerr << "unknown exception\n"; }
        }
        catch (...) {} // Diagnostic failure cannot interrupt healthy callbacks.
    }
    // Restore the prior state on normal return and exception unwinding, including
    // nested dispatches that must leave the outer dispatch protected.
    class ComponentDispatchScope
    {
    public:
        explicit ComponentDispatchScope(bool& active) : active_(active), previous_(active)
        { active_ = true; }
        ~ComponentDispatchScope() { active_ = previous_; }
        ComponentDispatchScope(const ComponentDispatchScope&) = delete;
        ComponentDispatchScope& operator=(const ComponentDispatchScope&) = delete;
    private:
        bool& active_;
        bool previous_;
    };
}

AActor::AActor()
{
    PrimaryActorTick.Target = this;
    rootComponent.owner_ = this;
    rootComponent.name  = "Root";
}

void AActor::RegisterAllActorTickFunctions(bool bRegister, bool bIncludeComponents)
{
    if (bRegister) { PrimaryActorTick.Target = this; PrimaryActorTick.RegisterTickFunction(world_); }
    else PrimaryActorTick.UnRegisterTickFunction();
    if (bIncludeComponents) for (const auto& component : components_) {
        if (bRegister && dynamic_cast<UScriptComponent*>(component.get()))
            component->PrimaryComponentTick.TickGroup = PrimaryActorTick.TickGroup;
        component->RegisterComponentTickFunctions(bRegister);
    }
}

void AActor::TickActor(float delta, ELevelTick, FActorTickFunction&) { Tick(delta); }
void AActor::DispatchActorTick(float delta, ELevelTick type, FActorTickFunction& tick)
{
    ComponentDispatchScope scope(dispatchingComponents_);
    if (!nativeTickFailed_) try { TickActor(delta, type, tick); }
    catch (...) { nativeTickFailed_ = true; ReportNativeFailure(*this, nullptr, "Tick"); }
}
void AActor::DispatchComponentTick(UActorComponent& component, float delta, ELevelTick type, FActorComponentTickFunction& tick)
{
    ComponentDispatchScope scope(dispatchingComponents_);
    if (component.IsEnabled() && !component.nativeTickFailed_)
        try { component.TickComponent(delta, type, &tick); }
        catch (...) { component.nativeTickFailed_ = true; ReportNativeFailure(*this, &component, "Tick"); }
}

AActor::~AActor()
{
    for (const auto& component : components_)
        if (auto* scene = dynamic_cast<USceneComponent*>(component.get())) scene->Detach();
    components_.clear();
    mesh = nullptr;
    physics = nullptr;
}

void AActor::AdoptComponent(UActorComponent* component)
{
    RequireComponentMutationAllowed();
    if (!component) return;
    if (component->GetOwner() && component->GetOwner() != this)
        throw std::invalid_argument("Component belongs to a different actor");
    if (component == &rootComponent)
        throw std::invalid_argument("The actor root is not a heap component");
    for (const auto& owned : components_)
        if (owned.get() == component) return;
    // Allocate the slot before taking ownership, so allocation failure leaves
    // the caller's pointer untouched.
    components_.emplace_back();
    components_.back().reset(component);
    component->owner_ = this;
}

void AActor::RemoveOwnedComponent(UActorComponent* component)
{
    RequireComponentMutationAllowed();
    auto it = std::find_if(components_.begin(), components_.end(),
        [component](const auto& owned) { return owned.get() == component; });
    if (it == components_.end()) return;
    if (auto* scene = dynamic_cast<USceneComponent*>(component)) scene->Detach();
    components_.erase(it);
}

bool AActor::RemoveNonSpatialComponent(UActorComponent* component)
{
    RequireComponentMutationAllowed();
    if (!component || component->GetOwner() != this || component == physics || component == mesh ||
        dynamic_cast<USceneComponent*>(component))
        return false;
    auto it = std::find_if(components_.begin(), components_.end(),
        [component](const auto& owned) { return owned.get() == component; });
    if (it == components_.end()) return false;
    components_.erase(it);
    return true;
}

void AActor::SetMesh(UMeshComponent* m)
{
    // Reserve before adoption: AttachTo then cannot allocate after the actor
    // becomes owner, so an allocation failure leaves the caller's component
    // untouched and avoids ambiguous ownership during unwinding.
    if (m && m->attachParent != &rootComponent)
        rootComponent.ReserveChildAttachment();
    AdoptComponent(m);
    if (mesh != m) RemoveOwnedComponent(mesh);
    mesh = m;
    if (m)
    {
        m->AttachTo(&rootComponent);
    }
}

void AActor::SetPhysics(UPrimitiveComponent* p)
{
    AdoptComponent(p);
    if (physics != p) RemoveOwnedComponent(physics);
    physics = p;
}

void AActor::DispatchBeginPlay(bool propagateFailure)
{
    ComponentDispatchScope dispatchScope(dispatchingComponents_);
    std::exception_ptr failure;
    nativeTickFailed_ = false;
    try { BeginPlay(); }
    catch (...) { nativeTickFailed_ = true; ReportNativeFailure(*this, nullptr, "BeginPlay"); failure = std::current_exception(); }
    for (const auto& component : components_)
    {
        component->nativeTickFailed_ = false;
        if (component->IsEnabled())
            try { component->BeginPlay(); }
            catch (...) { component->nativeTickFailed_ = true; ReportNativeFailure(*this, component.get(), "BeginPlay"); if (!failure) failure = std::current_exception(); }
    }
    if (failure && propagateFailure) std::rethrow_exception(failure);
}

void AActor::DispatchTick(float deltaSeconds, bool propagateFailure)
{
    ComponentDispatchScope dispatchScope(dispatchingComponents_);
    std::exception_ptr failure;
    if (!nativeTickFailed_)
        try { Tick(deltaSeconds); }
        catch (...) { nativeTickFailed_ = true; ReportNativeFailure(*this, nullptr, "Tick"); failure = std::current_exception(); }
    for (const auto& component : components_)
        if (component->IsEnabled() && !component->nativeTickFailed_)
            try { component->Tick(deltaSeconds); }
            catch (...) { component->nativeTickFailed_ = true; ReportNativeFailure(*this, component.get(), "Tick"); if (!failure) failure = std::current_exception(); }
    if (failure && propagateFailure) std::rethrow_exception(failure);
}

void AActor::DispatchEndPlay(bool propagateFailure)
{
    ComponentDispatchScope dispatchScope(dispatchingComponents_);
    std::exception_ptr failure;
    for (const auto& component : components_)
        if (component->IsEnabled() || component->RequiresEndPlay())
            try { component->EndPlay(); }
            catch (...) { ReportNativeFailure(*this, component.get(), "EndPlay"); if (!failure) failure = std::current_exception(); }
    try { EndPlay(); } catch (...) { ReportNativeFailure(*this, nullptr, "EndPlay"); if (!failure) failure = std::current_exception(); }
    if (failure && propagateFailure) std::rethrow_exception(failure);
}

void AActor::RequireComponentMutationAllowed() const
{
    if (dispatchingComponents_)
        throw std::logic_error("Cannot change actor components during lifecycle dispatch");
}

void AActor::Serialize(FArchive& ar)
{
    ar.Field("Name", name);
    int tickGroup = static_cast<int>(PrimaryActorTick.TickGroup);
    if (ar.IsLoading() || tickGroup != TG_PrePhysics) ar.Field("TickGroup", tickGroup);
    if (ar.IsLoading() && tickGroup >= 0 && tickGroup < TG_MAX) PrimaryActorTick.TickGroup = static_cast<ETickingGroup>(tickGroup);
    if (ar.IsLoading() || PrimaryActorTick.TickInterval != 0.f) ar.Field("TickInterval", PrimaryActorTick.TickInterval);
    if (ar.IsLoading() || CustomTimeDilation != 1.f) ar.Field("CustomTimeDilation", CustomTimeDilation);
    glm::vec3 loc = rootComponent.relLocation;
    glm::vec3 rot = rootComponent.relRotation;
    glm::vec3 scl = rootComponent.relScale;
    ar.Field("Loc",   loc);
    ar.Field("Rot",   rot);
    ar.Field("Scale", scl);
    if (ar.IsLoading())
    {
        rootComponent.relLocation = loc;
        rootComponent.relRotation = rot;
        rootComponent.relScale    = scl;
        rootComponent.MarkDirty();
    }
}

void AActor::Tick(float DeltaTime)
{
}

void AActor::BeginPlay()
{
}

void AActor::EndPlay()
{
}
