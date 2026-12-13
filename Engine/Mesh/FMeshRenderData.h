#pragma once
#include "RHIResources.h"
#include "FGPUMeshResource.h"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <functional>
#include <vector>

class FMeshReleaseQueue;
struct FMeshRenderData
{
    std::unique_ptr<FRHIBuffer> vertexBuffer, indexBuffer;
    std::unique_ptr<FRHIBuffer> patchVertices, patchIndices;
    FRHIVertexLayout layout;
    std::size_t indexCount = 0;
    std::uint64_t uploadedRevision = 0;
    std::uint64_t contextGeneration = 0;

    FMeshRenderData();
    ~FMeshRenderData();
    FMeshRenderData(const FMeshRenderData&) = delete;
    FMeshRenderData& operator=(const FMeshRenderData&) = delete;
    void QueueRelease() noexcept;
    std::weak_ptr<void> Lifetime() const { return lifetime_; }
    FGPUMeshResource resource;
    std::weak_ptr<FMeshReleaseQueue> releaseQueue;
private:
    std::shared_ptr<void> lifetime_;
};

class FMeshReleaseQueue : public std::enable_shared_from_this<FMeshReleaseQueue>
{
public:
    FMeshReleaseQueue(IMeshGPUUploadAdapter& adapter, FMeshGPUCacheStats& stats);
    void Enqueue(FMeshRenderData& data);
    void Drain() noexcept;
    void Submit(std::function<void()> command);
private:
    struct FPending {
        FGPUMeshResource resource;
        std::unique_ptr<FRHIBuffer> vertices, indices, patchVertices, patchIndices;
    };
    IMeshGPUUploadAdapter& adapter_;
    FMeshGPUCacheStats& stats_;
    std::vector<FPending> pending_;
    std::vector<std::function<void()>> commands_;
};
