#include "USphereComponent.h"
#include "../World/AActor.h"
#include "FArchive.h"

void USphereComponent::Serialize(FArchive& ar) { UPrimitiveComponent::Serialize(ar); ar.Field("Radius", radius); }

void USphereComponent::GetWorldBounds(glm::vec3& outMin, glm::vec3& outMax) const
{
    const glm::mat4& m = GetWorldMatrix();
    const glm::vec3 c = glm::vec3(m[3]);
    const float scale = glm::max(glm::length(glm::vec3(m[0])), glm::max(glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2]))));
    outMin = c - glm::vec3(radius * scale); outMax = c + glm::vec3(radius * scale);
}
