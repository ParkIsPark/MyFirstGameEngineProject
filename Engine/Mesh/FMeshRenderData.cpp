#include "FMeshRenderData.h"
#include "RenderCommand.h"
#include <utility>

FMeshRenderData::FMeshRenderData() : lifetime_(std::make_shared<int>(0)) {}
FMeshRenderData::~FMeshRenderData() { QueueRelease(); }
void FMeshRenderData::QueueRelease() noexcept
{
    if (IsRenderingThreadRunning() && !IsInRenderingThread()) {
        EnqueueRenderCommand("QueueMeshRelease", [this] { QueueRelease(); });
        FlushRenderingCommands();
        return;
    }
    if (!resource.contextGeneration) return;
    if (auto queue = releaseQueue.lock()) {
        queue->Enqueue(*this);
    }
}
FMeshReleaseQueue::FMeshReleaseQueue(IMeshGPUUploadAdapter& adapter, FMeshGPUCacheStats& stats)
    : adapter_(adapter), stats_(stats) {}
void FMeshReleaseQueue::Enqueue(FMeshRenderData& data)
{
    auto item = std::make_shared<FPending>();
    item->resource = data.resource;
    item->vertices = std::move(data.vertexBuffer);
    item->indices = std::move(data.indexBuffer);
    item->patchVertices = std::move(data.patchVertices);
    item->patchIndices = std::move(data.patchIndices);
    data.resource = {};
    data.contextGeneration = 0;
    data.uploadedRevision = 0;
    data.indexCount = 0;
    auto queue = shared_from_this();
    if (IsRenderingThreadRunning() && IsInRenderingThread()) pending_.push_back(std::move(*item));
    else EnqueueRenderCommand("ReleaseMesh", [queue, item] { queue->pending_.push_back(std::move(*item)); });
}
void FMeshReleaseQueue::Drain() noexcept
{
    for (auto& item : pending_) {
        const auto bufferGeneration = item.vertices ? item.vertices->ActiveContextGeneration() : 0;
        const auto activeGeneration = adapter_.ActiveContextGeneration();
        const auto releaseGeneration = bufferGeneration ? bufferGeneration : activeGeneration;
        if (item.resource.contextGeneration && item.resource.contextGeneration == releaseGeneration) {
            adapter_.Destroy(item.resource);
            ++stats_.releases;
        } else {
            adapter_.Abandon(item.resource);
            ++stats_.abandons;
        }
        item.vertices.reset(); item.indices.reset();
    }
    pending_.clear();
}

void FMeshReleaseQueue::Submit(std::function<void()> command)
{
    commands_.push_back(std::move(command));
    while (!commands_.empty()) {
        auto next = std::move(commands_.front());
        commands_.erase(commands_.begin());
        next();
    }
}
