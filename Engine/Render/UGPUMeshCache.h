#pragma once

#include "FGPUMeshResource.h"
#include "UMesh.h"
#include "FMeshRenderData.h"

#include <cstdint>
#include <unordered_map>

class UGPUMeshCache
{
public:
    // The adapter is borrowed and must outlive the cache. In a real GL adapter,
    // callers must Clear/change generation while the owning context is valid.
    explicit UGPUMeshCache(IMeshGPUUploadAdapter& uploadAdapter);
    ~UGPUMeshCache() noexcept;

    UGPUMeshCache(const UGPUMeshCache&) = delete;
    UGPUMeshCache& operator=(const UGPUMeshCache&) = delete;

    const FGPUMeshResource& Acquire(const UMesh& mesh,
                                    std::uint64_t contextGeneration);

    void SetDevice(FRHIDevice* device) { uploadAdapter_.SetDevice(device); }
    FRHIDevice* GetDevice() const noexcept { return uploadAdapter_.GetDevice(); }
    void BeginFrame();
    void ReleaseUnused() noexcept;
    void Clear() noexcept;

    const FMeshGPUCacheStats& Stats() const { return stats_; }

private:
    struct FEntry
    {
        FMeshRenderData* data = nullptr;
        std::weak_ptr<void> lifetime;
    };
    void PruneExpired() noexcept;
    void AbandonAll() noexcept;

    IMeshGPUUploadAdapter& uploadAdapter_;
    std::unordered_map<FMeshAssetId, FEntry> entries_;
    FMeshGPUCacheStats stats_;
    std::shared_ptr<FMeshReleaseQueue> releaseQueue_;
    std::uint64_t frame_ = 1;
    std::uint64_t contextGeneration_ = 0;
    bool hasContextGeneration_ = false;
};
