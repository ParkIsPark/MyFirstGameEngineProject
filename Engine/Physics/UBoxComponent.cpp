#include "UBoxComponent.h"
#include "../World/AActor.h"
#include "FArchive.h"

void UBoxComponent::Serialize(FArchive& ar) { UPrimitiveComponent::Serialize(ar); ar.Field("HalfExtents", halfExtents); }

void UBoxComponent::GetWorldBounds(glm::vec3& outMin, glm::vec3& outMax) const
{
    const glm::mat4& m = GetWorldMatrix();
    const glm::vec3 c = glm::vec3(m[3]);
    const glm::vec3 extent = glm::abs(glm::vec3(m[0])) * halfExtents.x + glm::abs(glm::vec3(m[1])) * halfExtents.y + glm::abs(glm::vec3(m[2])) * halfExtents.z;
    outMin = c - extent; outMax = c + extent;
}
