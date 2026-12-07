#include "FPrimitiveSceneProxy.h"
#include "../Mesh/UMeshComponent.h"
FMeshSceneProxy::FMeshSceneProxy(const UMeshComponent& component)
    : Owner(reinterpret_cast<std::uintptr_t>(component.GetOwner())), Snapshot(MakeRenderMeshSnapshot(component)), SharedMaterial(component.sharedMaterial),
      SharedRevision(SharedMaterial ? SharedMaterial->RuntimeRevision() : 0) {
    if (!component.sharedMaterial && component.hasMaterialOverride && Snapshot.materialOverride) {
        OwnedOverride = component.materialOverride;
        Snapshot.materialOverride->source = &*OwnedOverride;
    }
}

bool FMeshSceneProxy::MaterialChanged(const UMeshComponent& component) const {
    auto changed = [](const FResolvedRenderMaterial& material) {
        return material.source && material.source->RuntimeRevision() != material.runtimeRevision;
    };
    const Material* liveOverride = component.EffectiveOverride();
    if (bool(liveOverride) != bool(Snapshot.materialOverride)) return true;
    if (liveOverride) {
        if ((component.sharedMaterial != nullptr) != (SharedMaterial != nullptr) ||
            (component.sharedMaterial && component.sharedMaterial != SharedMaterial) ||
            liveOverride->RuntimeRevision() != Snapshot.materialOverride->runtimeRevision) return true;
    }
    for (const auto& material : Snapshot.materialSlots) if (changed(material)) return true;
    return false;
}
