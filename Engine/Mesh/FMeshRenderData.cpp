#include "FMeshRenderData.h"
#include <utility>

FMeshRenderData::FMeshRenderData() : lifetime_(std::make_shared<int>(0)) {}
FMeshRenderData::~FMeshRenderData() { QueueRelease(); }
void FMeshRenderData::QueueRelease() noexcept
{
    if (!resource.contextGeneration) return;
    if (auto queue = releaseQueue.lock()) {
        queue->Enqueue(*this);
    }
}
FMeshReleaseQueue::FMeshReleaseQueue(IMeshGPUUploadAdapter& adapter, FMeshGPUCacheStats& stats)
    : adapter_(adapter), stats_(stats) {}
void FMeshReleaseQueue::Enqueue(FMeshRenderData& data)
{
    pending_.emplace_back();
    auto& item = pending_.back();
    item.resource = data.resource;
    item.vertices = std::move(data.vertexBuffer);
    item.indices = std::move(data.indexBuffer);
    data.resource = {};
    data.contextGeneration = 0;
    data.uploadedRevision = 0;
    data.indexCount = 0;
}
void FMeshReleaseQueue::Drain() noexcept
{
    for (auto& item : pending_) {
        if (item.resource.contextGeneration && item.resource.contextGeneration == adapter_.ActiveContextGeneration()) {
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
