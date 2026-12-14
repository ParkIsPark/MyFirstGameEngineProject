#pragma once
#include "../Core/EngineAPI.h"
#include <glm/glm.hpp>
#include "../World/USceneComponent.h"

class AActor;
class FScene;
class FPrimitiveSceneProxy;

// Collision shape kind, used by UPhysicsWorld's narrowphase dispatch.
enum class EShape { Sphere, Box, Capsule };

// ---------------------------------------------------------------------------
// UPrimitiveComponent — Unreal-style physics/collision base.
//
// Combines rigid-body dynamics (mass/velocity/force/restitution/friction/
// gravity) with an *analytic collision-shape* interface. Promoted from the old
// PhysicalComponent (identical dynamics members) so physics no longer reads the
// render mesh (UMesh) or the legacy USurface -- the collision shape now lives in
// the component itself. Concrete shapes derive via UShapeComponent.
//
// Principle: collision shape != render mesh. One component = shape + body.
// ---------------------------------------------------------------------------
class ENGINE_API UPrimitiveComponent : public USceneComponent
{
public:
    // --- rigid-body dynamics (moved verbatim from PhysicalComponent) ---
    float mass        = 1.0f;   // 0 = static object (immovable)
    float restitution = 0.5f;   // bounciness: 0=inelastic, 1=perfectly elastic
    float friction    = 0.3f;   // surface friction coefficient

    float MaxDrawDistance = 0.0f; // Zero disables distance culling.
    bool bCastShadow = true;

    bool  bAffectedByGravity = true;

    // Simulate Physics (Unreal-style). false => STATIC: the body still collides
    // but never moves (immovable / infinite mass, no gravity). Use it for ground
    // planes and walls so dynamic bodies rest on them instead of pushing them.
    bool  bSimulate = true;

    glm::vec3 velocity   = glm::vec3(0.0f);
    glm::vec3 force      = glm::vec3(0.0f); // accumulated per frame
    bool      isGrounded = false;           // set by UPhysicsWorld on contact


    UPrimitiveComponent() = default;
    explicit UPrimitiveComponent(AActor* owner) : USceneComponent(owner) {}
    UPrimitiveComponent(const UPrimitiveComponent& other) : USceneComponent(other) { *this = other; }
    UPrimitiveComponent& operator=(const UPrimitiveComponent& other) {
        if (this != &other) {
            USceneComponent::operator=(other);
            mass = other.mass; restitution = other.restitution; friction = other.friction;
            MaxDrawDistance = other.MaxDrawDistance; bCastShadow = other.bCastShadow;
            bAffectedByGravity = other.bAffectedByGravity; bSimulate = other.bSimulate;
            velocity = other.velocity; force = other.force; isGrounded = other.isGrounded;
        }
        return *this;
    }
    virtual ~UPrimitiveComponent();
    virtual FPrimitiveSceneProxy* CreateSceneProxy() { return nullptr; }
    void DoDeferredRenderUpdates() override;
    FPrimitiveSceneProxy* SceneProxy = nullptr;
    FScene* RenderScene = nullptr;
    std::string_view TypeName() const override { return "Primitive"; }
    void Serialize(FArchive& ar) override;

    // Static when physics simulation is off or mass is zero: collides but never moves.
    bool IsStatic() const;

    // World-space center of this component.
    glm::vec3 WorldCenter() const;

    void AddForce(const glm::vec3& f);
    void Integrate(float dt);
    void ClearForces();

    virtual void GetWorldBounds(glm::vec3& outMin, glm::vec3& outMax) const;
};
