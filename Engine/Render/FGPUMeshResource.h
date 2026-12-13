#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "Vertex.h"

struct FMeshRenderData;
class FRHIDevice;

struct FGPUMeshResource
{
    std::uint64_t uploadIdentity = 0;
    std::uint64_t uploadedRevision = 0;
    std::uint64_t contextGeneration = 0;
    std::size_t indexCount = 0;
};

struct FMeshGPUUploadView
{
    const Vertex* vertices = nullptr;
    std::size_t vertexCount = 0;
    const std::uint32_t* indices = nullptr;
    std::size_t indexCount = 0;
};

class IMeshGPUUploadAdapter
{
public:
    virtual ~IMeshGPUUploadAdapter() = default;

    virtual std::uint64_t ActiveContextGeneration() const noexcept = 0;
    virtual void SetDevice(FRHIDevice*) noexcept {}
    virtual FRHIDevice* GetDevice() const noexcept { return nullptr; }
    virtual void TransferBuffers(FMeshRenderData&) {}
    virtual bool ReuploadRenderData(FGPUMeshResource& resource,
                                    const FMeshGPUUploadView& upload,
                                    FMeshRenderData&, std::string& diagnostic) noexcept
    { return Reupload(resource, upload, diagnostic); }
    virtual bool ReuploadVertexRange(FGPUMeshResource&, const FMeshGPUUploadView&,
                                     FMeshRenderData&, std::size_t, std::size_t,
                                     std::size_t&, std::string&) noexcept { return false; }
    virtual FGPUMeshResource CreateAndUpload(const FMeshGPUUploadView& upload,
                                             std::uint64_t contextGeneration) = 0;
    virtual bool Reupload(FGPUMeshResource& resource,
                          const FMeshGPUUploadView& upload,
                          std::string& diagnostic) noexcept = 0;
    virtual void Destroy(FGPUMeshResource& resource) noexcept = 0;
    virtual void Abandon(FGPUMeshResource& resource) noexcept = 0;
};

struct FMeshGPUCacheStats
{
    // Lifetime totals remain monotonic across Clear/context invalidation.
    // residentResources alone reflects the current cache contents.
    std::size_t residentResources = 0;
    std::uint64_t uploads = 0;
    std::uint64_t reuploads = 0;
    std::uint64_t rangeReuploads = 0, vertexBytesUploaded = 0, indexBytesUploaded = 0, patchBytesUploaded = 0;
    std::uint64_t failedReuploads = 0;
    std::uint64_t releases = 0;
    std::uint64_t abandons = 0;
};
