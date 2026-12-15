#include "UMeshComponent.h"
#include "../World/UWorld.h"
#include "../World/AActor.h"
#include "../Render/FScene.h"
#include "../Render/RenderingThread.h"
#include <cassert>

void UMeshComponent::SetVisible(bool visible) {
    assert(IsInGameThread());
    if (visible_ == visible) return;
    visible_ = visible;
    auto* world = GetOwner() ? GetOwner()->GetWorld() : nullptr;
    auto* scene = world ? world->GetRenderScene() : nullptr;
    if (scene) { if (visible) scene->AddPrimitive(this); else scene->RemovePrimitive(this); }
}
#include "UMesh.h"
#include "UMaterial.h"
#include "URay.h"
#include "FArchive.h"
#include "../Render/RenderingThread.h"
#include "../Render/FPrimitiveSceneProxy.h"

REGISTER_COMPONENT("Mesh", UMeshComponent)

void UMeshComponent::GetWorldBounds(glm::vec3& outMin, glm::vec3& outMax) const
{
    if (!mesh || mesh->vertices.empty()) { outMin = outMax = GetWorldLocation(); return; }
    outMin = glm::vec3(GetWorldMatrix() * glm::vec4(mesh->vertices.front().position, 1.f));
    outMax = outMin;
    for (const auto& vertex : mesh->vertices) {
        const glm::vec3 point(GetWorldMatrix() * glm::vec4(vertex.position, 1.f));
        outMin = glm::min(outMin, point); outMax = glm::max(outMax, point);
    }
}

const Material& UMeshComponent::GetMaterial() const
{
    if (const Material* o = EffectiveOverride()) return *o;
    static const Material kDefault;
    return mesh ? mesh->material : kDefault;
}

bool UMeshComponent::intersect(const URay& worldRay,
                               float& outT, int& outTri, float& outU, float& outV) const
{
    if (!mesh) return false;
    return mesh->intersect(worldRay, GetWorldMatrix(), outT, outTri, outU, outV);
}

void UMeshComponent::Serialize(FArchive& ar)
{
    // World loading constructs components before adoption; an owned component
    // may already be observed by an in-flight frame, so drain before any field
    // or material data changes. Undo/PIE clone components into fresh objects.
    if (ar.IsLoading() && GetOwner()) FlushRenderingCommands();
    USceneComponent::Serialize(ar);
    ar.Field("MaxDrawDistance", MaxDrawDistance); ar.Field("CastShadow", bCastShadow);
    const bool meshSaved=ar.IsLoading() && ar.HasField("Mesh");
    ar.Field("Mesh", meshRef);
    ar.Field("Material", materialRef);      // shared material asset (Content/x.material)
    ar.Field("UVTiling", uvTiling);         // per-instance texture repeat
    ar.Field("HasMatOverride", hasMaterialOverride);
    if (hasMaterialOverride) materialOverride.Serialize(ar);
    if (ar.IsLoading())
    {
        if (hasMaterialOverride) UMaterial::LoadTextureForDeserialization(materialOverride);
        if (meshSaved)                         mesh = meshRef.empty() ? nullptr : UMesh::Resolve(meshRef);
        if (!materialRef.empty())              sharedMaterial = UMaterial::Resolve(materialRef);
        MarkRenderStateDirty();
    }
}

FPrimitiveSceneProxy* UMeshComponent::CreateSceneProxy() { return mesh ? new FMeshSceneProxy(*this) : nullptr; }
