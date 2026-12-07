#pragma once
#include "FRenderScene.h"
#include <cstdint>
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
    bool MaterialChanged() const;
    const AActor* Owner = nullptr;
    FRenderMeshInstance Snapshot;
    const Material* SharedMaterial = nullptr;
    std::uint64_t SharedRevision = 0;
    mutable std::uint64_t DrawCommandGeometryRevision = 0;
    mutable bool DrawCommandsInitialized = false;
    mutable std::vector<FMeshDrawCommand> DrawCommands;
};
