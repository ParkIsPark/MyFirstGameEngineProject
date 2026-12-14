#pragma once
#include "../Core/EngineAPI.h"
#include "LightComponent.h"

class ENGINE_API UDirectionalLightComponent : public LightComponent
{
public:
    using LightComponent::LightComponent;

    bool castShadows = true;
    // World-space direction of travel, along the component's local -Z.
    glm::vec3 Direction() const;
    std::string_view TypeName() const override { return "DirectionalLight"; }
    void Serialize(FArchive& ar) override;
};
