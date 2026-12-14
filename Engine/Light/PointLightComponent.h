#pragma once
#include "../Core/EngineAPI.h"
#include "LightComponent.h"

// Point light component. World position comes from the scene-graph transform
// (GetWorldLocation()); color/intensity are inherited from LightComponent.
// (Serialized TypeName stays "PointLight" for .world back-compat.)
class ENGINE_API PointLightComponent : public LightComponent
{
public:
    float AttenuationRadius = 0.f; // Zero preserves unlimited inverse-square light.
    PointLightComponent();
    PointLightComponent(glm::vec3 color, glm::vec3 intensity);

    std::string_view TypeName() const override { return "PointLight"; }
    void        Serialize(FArchive& ar) override;
};
