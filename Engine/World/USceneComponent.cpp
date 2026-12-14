#include "USceneComponent.h"
#include "FArchive.h"
#include "../Render/RenderingThread.h"
#include <cassert>
#include <cstdio>

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>

REGISTER_COMPONENT("Scene", USceneComponent)

long USceneComponent::s_recomputeCount = 0;

// Compose a T*R*S matrix. NOTE: this repo's GLM build takes rotation angles in
// DEGREES (no GLM_FORCE_RADIANS), so Euler degrees are passed directly. This is
// the same convention the old UMeshComponent::composeTRS used.
static glm::mat4 composeTRS(const glm::vec3& t, const glm::vec3& rDeg, const glm::vec3& s)
{
    glm::mat4 m(1.0f);
    m = glm::translate(m, t);
    m = glm::rotate(m, rDeg.z, glm::vec3(0.0f, 0.0f, 1.0f));
    m = glm::rotate(m, rDeg.y, glm::vec3(0.0f, 1.0f, 0.0f));
    m = glm::rotate(m, rDeg.x, glm::vec3(1.0f, 0.0f, 0.0f));
    m = glm::scale(m, s);
    return m;
}

USceneComponent::USceneComponent(const USceneComponent& other)
    : UActorComponent(other), name(other.name), relLocation(other.relLocation),
      relRotation(other.relRotation), relScale(other.relScale)
{
    UpdateComponentToWorld();
}

USceneComponent& USceneComponent::operator=(const USceneComponent& other)
{
    if (this == &other) return *this;
    UActorComponent::operator=(other);
    name = other.name;
    relLocation = other.relLocation;
    relRotation = other.relRotation;
    relScale = other.relScale;
    UpdateComponentToWorld();
    return *this;
}

USceneComponent::~USceneComponent()
{
    // Unhook from the graph so no dangling pointers survive this node.
    if (attachParent)
    {
        auto& sib = attachParent->children;
        sib.erase(std::remove(sib.begin(), sib.end(), this), sib.end());
        attachParent = nullptr;
    }
    for (USceneComponent* c : children)
    {
        c->attachParent = nullptr;
        c->UpdateComponentToWorld();
    }
    children.clear();
}

glm::mat4 USceneComponent::GetRelativeMatrix() const
{
    return composeTRS(relLocation, relRotation, relScale);
}

const glm::mat4& USceneComponent::GetWorldMatrix() const
{
    return componentToWorld_;
}

glm::vec3 USceneComponent::GetWorldLocation() const
{
    return glm::vec3(GetWorldMatrix()[3]);
}

void USceneComponent::UpdateComponentToWorld()
{
    assert(IsInGameThread());
    componentToWorld_ = attachParent ? attachParent->GetWorldMatrix() * GetRelativeMatrix() : GetRelativeMatrix();
    ++s_recomputeCount;
    MarkRenderTransformDirty();
    for (USceneComponent* c : children) c->UpdateComponentToWorld();
}

void USceneComponent::SetRelativeTransform(const glm::vec3& loc, const glm::vec3& rotDeg, const glm::vec3& scale)
{
    assert(IsInGameThread());
    relLocation = loc; relRotation = rotDeg; relScale = scale;
    UpdateComponentToWorld();
}

void USceneComponent::AttachTo(USceneComponent* parent)
{
    for (auto* ancestor = parent; ancestor; ancestor = ancestor->attachParent) {
        if (ancestor == this) {
            std::fprintf(stderr, "[World] rejected self or cyclic component attachment\n");
            return;
        }
    }
    if (attachParent == parent) return;
    if (attachParent)
    {
        auto& sib = attachParent->children;
        sib.erase(std::remove(sib.begin(), sib.end(), this), sib.end());
    }
    attachParent = parent;
    if (parent) parent->children.push_back(this);
    UpdateComponentToWorld();
}

void USceneComponent::Detach()
{
    AttachTo(nullptr);
}

void USceneComponent::ReserveChildAttachment()
{
    children.reserve(children.size() + 1);
}

void USceneComponent::Serialize(FArchive& ar)
{
    UActorComponent::Serialize(ar);
    ar.Field("Name",  name);
    ar.Field("Loc",   relLocation);
    ar.Field("Rot",   relRotation);
    ar.Field("Scale", relScale);
    if (ar.IsLoading()) UpdateComponentToWorld();
}
