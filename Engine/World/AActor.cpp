#include "AActor.h"
#include "APostProcessVolume.h"
#include "../Physics/UShapeComponent.h"
#include "../Mesh/UMeshComponent.h"
#include "../Light/ALight.h"
#include "../Light/PointLightComponent.h"
#include "../Light/UDirectionalLightComponent.h"
#include "../Light/EnvironmentLightComponent.h"
#include "../Mesh/UMesh.h"
#include "FArchive.h"
#include "UWorld.h"
#include "../Render/FScene.h"
#include "../Script/UScriptComponent.h"
#include "../Script/FLuaActorHandle.h"
#include <algorithm>
#include <stdexcept>
#include <exception>
#include <iostream>

REGISTER_ACTOR("Actor", AActor)

AActor* CreateBasicActor(const std::string& type)
{
    if (type == "Light") return new ALight(new PointLightComponent(glm::vec3(1.f),glm::vec3(1.f)));
    if (type == "DirectionalLight") { auto* a=new ALight(new UDirectionalLightComponent()); a->SetActorRotation(glm::vec3(-50.f,-35.f,0.f)); return a; }
    if (type == "EnvLight") return new ALight(new EnvironmentLightComponent(glm::vec3(1.f),glm::vec3(1.f)));
    if (type != "Cube" && type != "Sphere" && type != "Plane") return nullptr;
    const char* ref=type=="Cube"?"/Engine/BasicShapes/Cube.mesh":type=="Plane"?"/Engine/BasicShapes/Plane.mesh":"/Engine/BasicShapes/Sphere.mesh";
    auto actor=std::make_unique<AActor>(); auto component=std::make_unique<UMeshComponent>();
    component->mesh=UMesh::Resolve(ref); component->meshRef=ref; component->hasMaterialOverride=true;
    component->materialOverride.baseColor=glm::vec3(.7f); component->materialOverride.roughness=.2425356f;
    actor->SetMesh(component.get()); component.release(); return actor.release();
}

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
    // Concurrent and nested dispatches each hold one guard until they return.
    class ComponentDispatchScope
    {
    public:
        explicit ComponentDispatchScope(std::atomic<int>& active) : active_(active) { ++active_; }
        ~ComponentDispatchScope() { --active_; }
        ComponentDispatchScope(const ComponentDispatchScope&) = delete;
        ComponentDispatchScope& operator=(const ComponentDispatchScope&) = delete;
    private:
        std::atomic<int>& active_;
    };
}

AActor::AActor()
{
    PrimaryActorTick.Target = this;
    RootComponent = new USceneComponent();
    RootComponent->name = "DefaultSceneRoot";
    AdoptComponent(RootComponent);
}

void AActor::SetRootComponent(USceneComponent* component, bool preserveOldDefault)
{
    RequireComponentMutationAllowed();
    if (!component || component == RootComponent) return;
    AdoptComponent(component);
    USceneComponent* old = RootComponent;
    if (old) {
        const auto loc = old->relLocation, rot = old->relRotation, scale = old->relScale;
        USceneComponent* parent = old->attachParent;
        component->Detach();
        const auto children = old->children;
        for (USceneComponent* child : children) child->AttachTo(component);
        old->Detach();
        component->SetRelativeTransform(loc, rot, scale);
        component->AttachTo(parent);
    }
    RootComponent = component;
    const auto* light = dynamic_cast<ALight*>(this);
    if (!preserveOldDefault && old && old->TypeName() == "Scene" && old->name == "DefaultSceneRoot" &&
        old != mesh && old != physics && (!light || old != light->lightComp)) RemoveOwnedComponent(old);
    else if (old) { old->SetRelativeTransform(glm::vec3(0.f), glm::vec3(0.f), glm::vec3(1.f)); old->AttachTo(component); }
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
    UnregisterLuaActor(*this);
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
    for (const auto& owned : components_)
        if (owned.get() == component) return;
    // Allocate the slot before taking ownership, so allocation failure leaves
    // the caller's pointer untouched.
    components_.emplace_back();
    components_.back().reset(component);
    component->owner_ = this;
    try {
        if (world_) if (auto* volume = dynamic_cast<UPostProcessComponent*>(component)) world_->RegisterPostProcessVolume(volume);
        if (world_ && world_->GetRenderScene())
            if (auto* primitive = dynamic_cast<UPrimitiveComponent*>(component)) {
                world_->GetRenderScene()->AddPrimitive(primitive);
                if (primitive->SceneProxy) primitive->UActorComponent::DoDeferredRenderUpdates();
            }
        if (world_ && component->GetRenderDirtyFlags()) world_->MarkActorComponentForNeededEndOfFrameUpdate(component);
    } catch (...) {
        if(world_) {
            if(auto* volume=dynamic_cast<UPostProcessComponent*>(component)) world_->UnregisterPostProcessVolume(volume);
            if(auto* primitive=dynamic_cast<UPrimitiveComponent*>(component)) if(world_->GetRenderScene()) world_->GetRenderScene()->RemovePrimitive(primitive);
            world_->ClearActorComponentEndOfFrameUpdate(component);
        }
        component->owner_ = nullptr;
        components_.back().release();
        components_.pop_back();
        throw;
    }
}

void AActor::RemoveOwnedComponent(UActorComponent* component)
{
    RequireComponentMutationAllowed();
    auto it = std::find_if(components_.begin(), components_.end(),
        [component](const auto& owned) { return owned.get() == component; });
    if (it == components_.end()) return;
    if (world_) if (auto* volume = dynamic_cast<UPostProcessComponent*>(component)) world_->UnregisterPostProcessVolume(volume);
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

bool AActor::RemoveEditableComponent(UActorComponent* component)
{
    RequireComponentMutationAllowed();
    if (!component || component->GetOwner() != this || !component->defaultSubobjectName.empty()) return false;
    const auto* light = dynamic_cast<ALight*>(this);
    if (light && component == light->lightComp) return false;
    if (component == mesh) { SetMesh(nullptr); return true; }
    if (component == physics) { SetPhysics(nullptr); return true; }
    if (component == RootComponent) return false;
    if (auto* scene = dynamic_cast<USceneComponent*>(component)) {
        if (!scene->children.empty()) return false;
        RemoveOwnedComponent(scene); return true;
    }
    return RemoveNonSpatialComponent(component);
}

void AActor::SetMesh(UMeshComponent* m)
{
    RequireComponentMutationAllowed();
    if (m == mesh) return;
    // Reserve before adoption: AttachTo then cannot allocate after the actor
    // becomes owner, so an allocation failure leaves the caller's component
    // untouched and avoids ambiguous ownership during unwinding.
    if (m && mesh != RootComponent && m != RootComponent && m->attachParent != RootComponent)
        RootComponent->ReserveChildAttachment();
    AdoptComponent(m);
    UMeshComponent* previous = mesh;
    if (previous && previous == RootComponent) {
        USceneComponent* replacement = m;
        if (!replacement) { replacement = new USceneComponent(); replacement->name = "DefaultSceneRoot"; }
        SetRootComponent(replacement);
    }
    if (previous) RemoveOwnedComponent(previous);
    mesh = m;
    if (m) m->MarkRenderStateDirty();
    if (m && m != RootComponent)
    {
        m->AttachTo(RootComponent);
    }
}

void AActor::SetPhysics(UShapeComponent* p)
{
    RequireComponentMutationAllowed();
    if (p == physics) return;
    AdoptComponent(p);
    UShapeComponent* previous = physics;
    if (previous == RootComponent) {
        USceneComponent* replacement = p;
        if (!replacement) { replacement = new USceneComponent(); replacement->name = "DefaultSceneRoot"; }
        SetRootComponent(replacement);
    }
    if (previous) RemoveOwnedComponent(previous);
    physics = p;
    if (p && RootComponent->name == "DefaultSceneRoot") SetRootComponent(p);
    else if (p && p != RootComponent) p->AttachTo(RootComponent);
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
    glm::vec3 loc = RootComponent->relLocation;
    glm::vec3 rot = RootComponent->relRotation;
    glm::vec3 scl = RootComponent->relScale;
    ar.Field("Loc",   loc);
    ar.Field("Rot",   rot);
    ar.Field("Scale", scl);
    if (ar.IsLoading())
    {
        RootComponent->relLocation = loc;
        RootComponent->relRotation = rot;
        RootComponent->relScale    = scl;
        RootComponent->UpdateComponentToWorld();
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
