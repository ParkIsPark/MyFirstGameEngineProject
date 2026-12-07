#pragma once
#include "FRHIDevice.h"
#include <cstdint>
#include <memory>
#include <vector>

// Owns pooled textures across graphs. Extracted textures stay pinned until ReleaseExtraction.
class FRDGResourcePool {
public:
    static constexpr std::uint64_t TrimAfterFrames = 120;
    FRDGResourcePool() = default;
    ~FRDGResourcePool() = default;
    FRDGResourcePool(const FRDGResourcePool&) = delete;
    FRDGResourcePool& operator=(const FRDGResourcePool&) = delete;
    void BeginFrame(std::uint64_t contextGeneration);
    FRHITexture* Acquire(FRHIDevice& device, const FRHITextureDesc& desc);
    void Release(FRHITexture* texture);
    void PinExtraction(FRHITexture* texture);
    void ReleaseExtraction(FRHITexture* texture);
    void Trim();
    void Reset(std::uint64_t activeGeneration);
    std::size_t AllocationCount() const { return allocationCount_; }
    std::size_t ReleaseCount() const { return releaseCount_; }
private:
    struct FEntry { std::unique_ptr<FRHITexture> texture; bool used = false; bool extracted = false; std::uint64_t lastFrame = 0; };
    std::vector<FEntry> entries_;
    std::uint64_t generation_ = 0, frame_ = 0;
    std::size_t allocationCount_ = 0;
    std::size_t releaseCount_ = 0;
};
