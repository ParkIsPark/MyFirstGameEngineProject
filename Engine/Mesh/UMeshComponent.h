#pragma once
#include "../Core/EngineAPI.h"
#include <glm/glm.hpp>
#include "../Physics/UPrimitiveComponent.h"
#include "Material.h"          // per-instance material override
#include "UMesh.h"

struct URay;

class FMeshAssetRef {
public:
    FMeshAssetRef() = default;
    FMeshAssetRef& operator=(UMesh* value) {
        auto owner = UMesh::PinResolved(value);
        value_ = value;
        owner_ = std::move(owner);
        return *this;
    }
    operator UMesh*() const { return value_; }
    UMesh* operator->() const { return value_; }
    const std::shared_ptr<UMesh>& Owner() const { return owner_; }
private:
    UMesh* value_ = nullptr;
    std::shared_ptr<UMesh> owner_;
};

// ---------------------------------------------------------------------------
// UMeshComponent — per-actor mesh instance (Unreal StaticMeshComponent analogue).
//
// A USceneComponent that points at a shared UMesh asset. Its relative transform
// (relLocation/relRotation/relScale, inherited) is the offset from its attach
// parent (the owning actor's root component); the world transform comes from
// USceneComponent::GetWorldMatrix() walking the attachment chain.
// ---------------------------------------------------------------------------
class ENGINE_API UMeshComponent : public UPrimitiveComponent
{
public:
    UMeshComponent() { bSimulate = false; }
    bool IsVisible() const noexcept { return visible_; }
    void SetVisible(bool visible);
    FPrimitiveSceneProxy* CreateSceneProxy() override;
    FMeshAssetRef mesh;                // pins resolved assets; other meshes remain externally owned
    std::string meshRef;               // descriptor ("Sphere 2 32 16") or "Content/x.mesh"

    // per-instance material override (applied over mesh->material)
    Material materialOverride;
    bool     hasMaterialOverride = false;

    // Shared material ASSET (Content/x.material). When set, it wins over the
    // override/mesh material; it is a SHARED pointer from UMaterial::Resolve, so
    // editing it changes every component that references the same path.
    std::string materialRef;
    Material*   sharedMaterial = nullptr;   // resolved from materialRef (not owned)

    // Per-instance texture repeat (UV scale). This lives on the COMPONENT, not the
    // (shared) material, so the same material can tile differently per object.
    // 1 = stretch once; larger = repeat more. Applied on top of the mesh UVs.
    glm::vec2 uvTiling = glm::vec2(1.0f);

    // The single material to render this mesh with, or nullptr to fall back to the
    // mesh's own per-triangle slots. Precedence: shared asset > override > slots.
    const Material* EffectiveOverride() const
    { return sharedMaterial ? sharedMaterial : (hasMaterialOverride ? &materialOverride : nullptr); }
    // Convenience whole-mesh material (shared > override > mesh default).
    const Material& GetMaterial() const;
    void GetWorldBounds(glm::vec3& outMin, glm::vec3& outMax) const override;

    // World-space ray -> mesh-local (via GetWorldMatrix) -> UMesh::intersect.
    bool intersect(const URay& worldRay,
                   float& outT, int& outTri, float& outU, float& outV) const;

    std::string_view TypeName() const override { return "Mesh"; }
    void        Serialize(FArchive& ar) override;   // base + material override
private:
    bool visible_ = true;
};
