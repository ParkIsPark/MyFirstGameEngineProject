#pragma once
#include "../Core/EngineAPI.h"
#include "UShapeComponent.h"

// Analytic sphere collider + rigid body. Center = owner->position.
class ENGINE_API USphereComponent : public UShapeComponent
{
public:
    float radius = 0.5f;

    using UShapeComponent::UShapeComponent;

    EShape GetShape() const override { return EShape::Sphere; }
    std::string_view TypeName() const override { return "Sphere"; }
    void Serialize(FArchive& ar) override;
    void   GetWorldBounds(glm::vec3& outMin, glm::vec3& outMax) const override;
};
