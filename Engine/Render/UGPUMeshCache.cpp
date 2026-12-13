#include "RenderCommand.h"
#include "UGPUMeshCache.h"
#include <limits>
#include <stdexcept>
#include <string>

namespace {
FMeshGPUUploadView UploadView(const UMesh& mesh)
{
    return {mesh.vertices.empty() ? nullptr : mesh.vertices.data(), mesh.vertices.size(),
            mesh.indices.empty() ? nullptr : mesh.indices.data(), mesh.indices.size()};
}
}
UGPUMeshCache::UGPUMeshCache(IMeshGPUUploadAdapter& adapter)
    : uploadAdapter_(adapter), releaseQueue_(std::make_shared<FMeshReleaseQueue>(adapter,stats_)) {}
UGPUMeshCache::~UGPUMeshCache() noexcept { Clear(); }

const FGPUMeshResource& UGPUMeshCache::Acquire(const UMesh& mesh, std::uint64_t generation)
{
    if (!generation || uploadAdapter_.ActiveContextGeneration()!=generation)
        throw std::invalid_argument("GPU mesh cache context generation does not match the active context");
    PruneExpired();
    if (hasContextGeneration_ && contextGeneration_!=generation) AbandonAll();
    contextGeneration_=generation; hasContextGeneration_=true;
    if (!mesh.renderData_) mesh.renderData_=std::make_unique<FMeshRenderData>();
    auto& data=*mesh.renderData_;
    auto found=entries_.find(mesh.AssetId());
    if (found==entries_.end() && data.resource.contextGeneration==generation) {
        found=entries_.emplace(mesh.AssetId(),FEntry{&data,data.Lifetime()}).first;
        stats_.residentResources=entries_.size();
    }
    if (data.resource.contextGeneration && data.resource.contextGeneration!=generation)
        data.QueueRelease();
    if (found==entries_.end() || !data.resource.contextGeneration) {
        FGPUMeshResource created;
        releaseQueue_->Submit([&] { created=uploadAdapter_.CreateAndUpload(UploadView(mesh),generation); });
        if (!created.contextGeneration || created.contextGeneration!=generation) {
            uploadAdapter_.Abandon(created);
            throw std::runtime_error("GPU mesh upload returned an invalid context generation label");
        }
        data.resource=created; data.releaseQueue=releaseQueue_;
        try {
            uploadAdapter_.TransferBuffers(data);
            data.resource.uploadedRevision=mesh.GeometryRevision();
            data.resource.indexCount=mesh.indices.size();
            data.contextGeneration=generation; data.uploadedRevision=mesh.GeometryRevision(); data.indexCount=mesh.indices.size();
            found=entries_.emplace(mesh.AssetId(),FEntry{&data,data.Lifetime()}).first;
        } catch (...) {
            if (data.resource.contextGeneration == uploadAdapter_.ActiveContextGeneration())
                uploadAdapter_.Destroy(data.resource);
            else
                uploadAdapter_.Abandon(data.resource);
            data.vertexBuffer.reset(); data.indexBuffer.reset();
            data.resource={}; data.contextGeneration=0; data.uploadedRevision=0; data.indexCount=0;
            data.releaseQueue.reset();
            throw;
        }
        ++stats_.uploads; stats_.residentResources=entries_.size();
        stats_.vertexBytesUploaded+=mesh.vertices.size()*sizeof(Vertex); stats_.indexBytesUploaded+=mesh.indices.size()*sizeof(std::uint32_t);
    } else if (data.resource.uploadedRevision!=mesh.GeometryRevision()) {
        std::string diagnostic; bool success=false, ranged=false; std::size_t first=0,count=0,patchBytes=0;
        const bool canRange=mesh.VertexRangeSince(data.resource.uploadedRevision,first,count);
        releaseQueue_->Submit([&] {
            if(canRange) ranged=uploadAdapter_.ReuploadVertexRange(data.resource,UploadView(mesh),data,first,count,patchBytes,diagnostic);
            success=ranged || uploadAdapter_.ReuploadRenderData(data.resource,UploadView(mesh),data,diagnostic);
        });
        if (!success) { ++stats_.failedReuploads; throw std::runtime_error(diagnostic.empty() ? "GPU mesh reupload failed" : diagnostic); }
        if(ranged) { ++stats_.rangeReuploads; stats_.vertexBytesUploaded+=count*sizeof(Vertex); stats_.patchBytesUploaded+=patchBytes; }
        else { stats_.vertexBytesUploaded+=mesh.vertices.size()*sizeof(Vertex); stats_.indexBytesUploaded+=mesh.indices.size()*sizeof(std::uint32_t); }
        data.resource.uploadedRevision=mesh.GeometryRevision(); data.resource.indexCount=mesh.indices.size();
        data.uploadedRevision=mesh.GeometryRevision(); data.indexCount=mesh.indices.size(); ++stats_.reuploads;
    }
    return data.resource;
}
void UGPUMeshCache::PruneExpired() noexcept
{
    for (auto it=entries_.begin();it!=entries_.end();) {
        if (it->second.lifetime.expired() || !it->second.data->resource.contextGeneration)
            it=entries_.erase(it);
        else ++it;
    }
    stats_.residentResources=entries_.size();
}
void UGPUMeshCache::BeginFrame()
{
    releaseQueue_->Drain(); PruneExpired();
    if (frame_==std::numeric_limits<std::uint64_t>::max()) frame_=1; else ++frame_;
}
void UGPUMeshCache::ReleaseUnused() noexcept
{
    PruneExpired();
}
void UGPUMeshCache::Clear() noexcept
{
    if (IsRenderingThreadRunning() && !IsInRenderingThread()) {
        EnqueueRenderCommand("ReleaseMeshCache", [this] { Clear(); });
        FlushRenderingCommands();
        return;
    }
    for (auto& pair:entries_) if (!pair.second.lifetime.expired()) {
        auto owner=pair.second.data->releaseQueue.lock();
        if (owner.get()==releaseQueue_.get()) pair.second.data->QueueRelease();
    }
    releaseQueue_->Drain(); entries_.clear(); stats_.residentResources=0;
}
void UGPUMeshCache::AbandonAll() noexcept
{
    for (auto& pair:entries_) if (!pair.second.lifetime.expired()) {
        auto owner=pair.second.data->releaseQueue.lock();
        if (owner.get()==releaseQueue_.get()) pair.second.data->QueueRelease();
    }
    releaseQueue_->Drain(); entries_.clear(); stats_.residentResources=0;
}
