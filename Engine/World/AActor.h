#pragma once
#include "../Core/EngineAPI.h"
#include <map>
#include <string>
#include <glm/glm.hpp>
#include "USceneComponent.h"
#include <atomic>
#include <memory>
#include <type_traits>
#include <utility>
#include <stdexcept>

class UShapeComponent;
class UMeshComponent;

class ENGINE_API AActor
{
public:
    std::vector<std::pair<std::string, std::string>> unknownProps;
    std::vector<std::string> serializedFieldOrder;
    std::string unknownTypeName;
    AActor();
    virtual ~AActor();

    // Structural component APIs (AddComponent, AdoptComponent, and typed setters)
    // throw std::logic_error during any lifecycle dispatch, including actor hooks.
    // Rejection occurs before construction, ownership, alias, or hierarchy changes.
    template<class T, class... Args> T& AddComponent(Args&&... args)
    {
        static_assert(std::is_base_of_v<UActorComponent, T>, "T must be an actor component");
        RequireComponentMutationAllowed();
        auto component = std::make_unique<T>(std::forward<Args>(args)...);
        T& result = *component;
        AdoptComponent(component.get());
        component.release();
        return result;
    }
    template<class T, class... Args> T* CreateDefaultSubobject(const std::string& stableName, Args&&... args)
    {
        static_assert(std::is_base_of_v<UActorComponent, T>, "T must be an actor component");
        RequireComponentMutationAllowed();
        if (stableName.empty()) throw std::invalid_argument("default subobject name must not be empty");
        for (const auto& component : components_)
            if (component->defaultSubobjectName == stableName) throw std::invalid_argument("duplicate default subobject name");
        auto component = std::make_unique<T>(std::forward<Args>(args)...);
        component->defaultSubobjectName = stableName;
        T* result = component.get();
        AdoptComponent(result);
        component.release();
        return result;
    }
    template<class T> T* FindComponent() const
    {
        for (const auto& component : components_)
            if (auto* match = dynamic_cast<T*>(component.get())) return match;
        return nullptr;
    }
    const std::vector<std::unique_ptr<UActorComponent>>& Components() const { return components_; }
    // Adopts factory-created heap components; throws before touching a foreign owner.
    void AdoptComponent(UActorComponent* component);
    // Removes one owned non-spatial attachment. Scene components and the typed
    // mesh/physics aliases must continue through their specialized setters.
    bool RemoveNonSpatialComponent(UActorComponent* component);
    bool RemoveEditableComponent(UActorComponent* component);

    std::string name;                         // unique within a world (serialization id)
    FActorTickFunction PrimaryActorTick;
    float CustomTimeDilation = 1.f;
    UWorld* GetWorld() const { return world_; }
    void RegisterAllActorTickFunctions(bool bRegister, bool bIncludeComponents);
    virtual void TickActor(float DeltaTime, ELevelTick TickType, FActorTickFunction& ThisTickFunction);
    void DispatchActorTick(float DeltaTime, ELevelTick TickType, FActorTickFunction& TickFunction);
    void DispatchComponentTick(UActorComponent& Component, float DeltaTime, ELevelTick TickType, FActorComponentTickFunction& TickFunction);

    // The root scene component owns the actor's transform. Other components
    // attach under it (SetMesh / future attachments) to form the scene graph.
    USceneComponent*     RootComponent = nullptr;
    void SetRootComponent(USceneComponent* component, bool preserveOldDefault = false);
    USceneComponent* GetRootComponent() const { return RootComponent; }
    UMeshComponent*      mesh    = nullptr;   // non-owning alias; may itself be the root
    UShapeComponent* physics = nullptr;

    // ---- transform accessors delegated to the root component ----
    glm::vec3 GetActorLocation() const { return RootComponent->GetWorldLocation(); }
    void      SetActorLocation(const glm::vec3& v) { RootComponent->SetRelativeLocation(v); }
    glm::vec3 GetActorRotation() const { return RootComponent->relRotation; }
    void      SetActorRotation(const glm::vec3& v) { RootComponent->SetRelativeRotation(v); }
    glm::vec3 GetActorScale()    const { return RootComponent->relScale; }
    void      SetActorScale(const glm::vec3& v)    { RootComponent->SetRelativeScale(v); }
    glm::vec3 GetPosition()      const { return GetActorLocation(); } // back-compat alias

    // Sets the mesh instance and attaches it under the root component.
    void SetMesh(UMeshComponent* m);
    // Sets the physics component and wires the owner back-pointer.
    void SetPhysics(UShapeComponent* p);

    // ---- serialization contract (P2) ----
    virtual const char* TypeName() const { return "Actor"; }
    virtual void        Serialize(FArchive& ar);   // name + root transform

    virtual void Tick(float DeltaTime);

    // Every native failure is reported individually and later callbacks run.
    // Direct callers retain first-exception propagation; UWorld opts out after
    // reporting so a failed actor cannot interrupt its healthy neighbors.
    void DispatchBeginPlay(bool propagateFailure = true);
    void DispatchTick(float deltaSeconds, bool propagateFailure = true);
    void DispatchEndPlay(bool propagateFailure = true);

protected:
    void CheckComponentMutationAllowed() const { RequireComponentMutationAllowed(); }
    void RemoveOwnedComponent(UActorComponent* component);
    virtual void BeginPlay();
    virtual void EndPlay();

private:
    friend class UWorld;
    UWorld* world_ = nullptr;
    void RequireComponentMutationAllowed() const;
    std::atomic<int> dispatchingComponents_{0};
    bool nativeTickFailed_ = false;
    // Owns the root and all other components.
    std::vector<std::unique_ptr<UActorComponent>> components_;
};
// Editor and Lua share these engine-owned basic actor constructors.
ENGINE_API AActor* CreateBasicActor(const std::string& type);
