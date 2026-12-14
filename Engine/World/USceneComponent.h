#pragma once
#include "../Core/EngineAPI.h"
#include <glm/glm.hpp>
#include <cassert>
#include <string>
#include <vector>
#include "UActorComponent.h"
#include "../Render/RenderingThread.h"

class AActor;
class FArchive;

// ---------------------------------------------------------------------------
// USceneComponent (P1) — a transform node in the scene graph.
//
// Holds a relative transform (Loc/Rot/Scale in DEGREES — matches the engine's
// GLM build, no GLM_FORCE_RADIANS) and an attachment parent. The world matrix
// is the parent chain composed top-down: world = parent.world * relative.
// Setters immediately recompute this matrix and propagate to descendants.
// ---------------------------------------------------------------------------
class ENGINE_API USceneComponent : public UActorComponent
{
public:
    std::string name;

    glm::vec3 relLocation = glm::vec3(0.0f);
    glm::vec3 relRotation = glm::vec3(0.0f); // Euler XYZ, degrees
    glm::vec3 relScale    = glm::vec3(1.0f);

    USceneComponent*              attachParent = nullptr;
    std::vector<USceneComponent*> children;

    USceneComponent() = default;
    explicit USceneComponent(AActor* owner) : UActorComponent(owner) {}
    USceneComponent(const USceneComponent& other);
    USceneComponent& operator=(const USceneComponent& other);
    virtual ~USceneComponent();

    glm::mat4        GetRelativeMatrix() const;       // local T*R*S
    const glm::mat4& GetWorldMatrix() const;
    glm::vec3        GetWorldLocation() const;         // world-matrix translation

    void SetRelativeLocation(const glm::vec3& v) { assert(IsInGameThread()); relLocation = v; UpdateComponentToWorld(); }
    void SetRelativeRotation(const glm::vec3& v) { assert(IsInGameThread()); relRotation = v; UpdateComponentToWorld(); }
    void SetRelativeScale   (const glm::vec3& v) { assert(IsInGameThread()); relScale    = v; UpdateComponentToWorld(); }
    void SetRelativeTransform(const glm::vec3& loc, const glm::vec3& rotDeg, const glm::vec3& scale);
    void UpdateComponentToWorld();

    void AttachTo(USceneComponent* parent);           // re-parent (updates child lists)
    void Detach();                                     // detach from parent
    // Allows typed actor setters to make ownership transfer transactional: a
    // potential allocation happens before they adopt the incoming component.
    void ReserveChildAttachment();


    // ---- serialization contract (P2) ----
    std::string_view TypeName() const override { return "Scene"; }   // file Type tag
    virtual void        Serialize(FArchive& ar);               // name + rel transform

    // Test hook: total immediate world-matrix recomputations.
    static long s_recomputeCount;

private:
    glm::mat4 componentToWorld_ = glm::mat4(1.0f);
};
