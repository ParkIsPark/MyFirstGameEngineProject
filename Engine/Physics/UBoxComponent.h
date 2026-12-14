#pragma once
#include "../Core/EngineAPI.h"
#include "UShapeComponent.h"

// Analytic axis-aligned box collider + rigid body. Center = owner->position.
class ENGINE_API UBoxComponent : public UShapeComponent
{
public:
    glm::vec3 halfExtents = glm::vec3(0.5f);

    using UShapeComponent::UShapeComponent;

    EShape GetShape() const override { return EShape::Box; }
    std::string_view TypeName() const override { return "Box"; }
    void Serialize(FArchive& ar) override;
    void   GetWorldBounds(glm::vec3& outMin, glm::vec3& outMax) const override;
};
