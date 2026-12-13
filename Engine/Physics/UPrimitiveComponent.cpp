#include "UPrimitiveComponent.h"
#include "../World/AActor.h"
#include "FArchive.h"
#include "../Render/FScene.h"
#include "../World/UWorld.h"

void UPrimitiveComponent::Serialize(FArchive& ar)
{
    USceneComponent::Serialize(ar);
    ar.Field("Mass", mass); ar.Field("Restitution", restitution); ar.Field("Friction", friction);
    ar.Field("Gravity", bAffectedByGravity); ar.Field("Simulate", bSimulate);
    ar.Field("MaxDrawDistance", MaxDrawDistance); ar.Field("CastShadow", bCastShadow);
}

glm::vec3 UPrimitiveComponent::WorldCenter() const
{
    return GetWorldLocation();
}

bool UPrimitiveComponent::IsStatic() const
{
    const AActor* owner = GetOwner();
    return !bSimulate || mass <= 0.f || !owner || owner->GetRootComponent() != this;
}

void UPrimitiveComponent::GetWorldBounds(glm::vec3& outMin, glm::vec3& outMax) const
{
    outMin = outMax = GetWorldLocation();
}

// Dynamics are identical to the old PhysicalComponent -- this is the promotion
// target, so behaviour stays bit-for-bit the same.
void UPrimitiveComponent::AddForce(const glm::vec3& f)
{
    if (IsStatic()) return;
    force += f;
}

void UPrimitiveComponent::Integrate(float dt)
{
    AActor* owner = GetOwner();
    if (IsStatic() || !owner) return;

    glm::vec3 acceleration = force / mass;
    velocity += acceleration * dt;
    glm::vec3 displacement = velocity * dt;
    if (attachParent) displacement = glm::vec3(glm::inverse(attachParent->GetWorldMatrix()) * glm::vec4(displacement, 0.f));
    SetRelativeLocation(relLocation + displacement);
}

void UPrimitiveComponent::ClearForces()
{
    force = glm::vec3(0.0f);
}

UPrimitiveComponent::~UPrimitiveComponent() { if (RenderScene) RenderScene->RemovePrimitive(this); }
void UPrimitiveComponent::DoDeferredRenderUpdates() {
    const auto flags = GetRenderDirtyFlags();
    if (RenderScene) {
        if (flags & RD_RenderState) RenderScene->RecreatePrimitive(this);
        else if (flags & RD_Transform) RenderScene->UpdatePrimitiveTransform(this);
    } else if (GetOwner() && GetOwner()->GetWorld() && (flags & RD_RenderState)) {
        if (auto* scene = GetOwner()->GetWorld()->GetRenderScene()) scene->AddPrimitive(this);
    }
    UActorComponent::DoDeferredRenderUpdates();
}
