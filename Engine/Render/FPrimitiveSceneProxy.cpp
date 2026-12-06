#include "FPrimitiveSceneProxy.h"
#include "../Mesh/UMeshComponent.h"
FMeshSceneProxy::FMeshSceneProxy(const UMeshComponent& component)
    : Owner(component.GetOwner()), Snapshot(MakeRenderMeshSnapshot(component)), SharedMaterial(component.sharedMaterial),
      SharedRevision(SharedMaterial ? SharedMaterial->RuntimeRevision() : 0) {}

bool FMeshSceneProxy::MaterialChanged() const {
    auto changed = [](const FResolvedRenderMaterial& material) {
        return material.source && material.source->RuntimeRevision() != material.runtimeRevision;
    };
    if (Snapshot.materialOverride && changed(*Snapshot.materialOverride)) return true;
    for (const auto& material : Snapshot.materialSlots) if (changed(material)) return true;
    return false;
}
