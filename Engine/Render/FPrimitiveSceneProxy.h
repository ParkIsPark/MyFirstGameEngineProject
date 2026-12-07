#pragma once
#include "FRenderScene.h"
#include "Material.h"
#include <cstdint>
#include <optional>
class UMeshComponent;
class AActor;
class FPrimitiveSceneProxy;
struct FPrimitiveSceneInfo { FPrimitiveSceneProxy* Proxy = nullptr; int32_t PackedIndex = -1; };
class FPrimitiveSceneProxy {
public:
    virtual ~FPrimitiveSceneProxy() = default;
    FPrimitiveSceneInfo* GetPrimitiveSceneInfo() { return &info_; }
    const FPrimitiveSceneInfo* GetPrimitiveSceneInfo() const { return &info_; }
private:
    FPrimitiveSceneInfo info_{this, -1};
};
class FMeshSceneProxy : public FPrimitiveSceneProxy {
public:
    explicit FMeshSceneProxy(const UMeshComponent& component);
    bool MaterialChanged(const UMeshComponent& component) const;
    std::uintptr_t Owner = 0;
    std::optional<Material> OwnedOverride;
    FRenderMeshInstance Snapshot;
    const Material* SharedMaterial = nullptr;
    std::uint64_t SharedRevision = 0;
    mutable std::uint64_t DrawCommandGeometryRevision = 0;
    mutable bool DrawCommandsInitialized = false;
    mutable bool DrawCommandRebuildUnreported = false;
    mutable std::vector<FMeshDrawCommand> DrawCommands;
};
