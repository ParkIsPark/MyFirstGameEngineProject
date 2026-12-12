#include "UDirectionalLightComponent.h"
#include "FArchive.h"

REGISTER_COMPONENT("DirectionalLight", UDirectionalLightComponent)

glm::vec3 UDirectionalLightComponent::Direction() const
{
    const glm::vec3 forward = -glm::vec3(GetWorldMatrix()[2]);
    return glm::dot(forward, forward) > 1.e-12f ? glm::normalize(forward) : glm::vec3(0, 0, -1);
}

void UDirectionalLightComponent::Serialize(FArchive& ar)
{
    LightComponent::Serialize(ar);
    ar.Field("CastShadows", castShadows);
}
