#pragma once

#include "RHIResources.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>

struct FRenderQuality;
struct FPostProcessSettings;
class FRenderTarget;
class FRHIDevice;
class FRHITexture;

// Half-open runs index the immutable view settings. Points adjacent to
// Tonemap run there. Interleaved points fuse into neighbour reads/writes.
struct FPostProcessDraw {
    struct FRun { size_t begin = 0, end = 0; };
    FRun before, after;
    unsigned kernel = 0;
    bool applyExposure = false, fxaa = false;
    float weight = 1.0f, radius = 0.0f;
    FRHITexture* eyeAdaptation = nullptr;
    FRHITexture* bloom = nullptr;
    FRHITexture* gaussianOriginal = nullptr;
};

struct FInternalRenderSize
{
    int width = 0;
    int height = 0;
};

FInternalRenderSize ResolveInternalRenderSize(
    int outputWidth, int outputHeight, int ssaa, int maxTextureSize);

class UHybridPresentationPass
{
public:
    UHybridPresentationPass() = default;
    ~UHybridPresentationPass() noexcept;
    UHybridPresentationPass(const UHybridPresentationPass&) = delete;
    UHybridPresentationPass& operator=(const UHybridPresentationPass&) = delete;

    bool Init(std::uint64_t contextGeneration, FRHIDevice& device,
              std::string* diagnostic = nullptr);
    bool Resize(int internalWidth, int internalHeight,
                std::uint64_t contextGeneration, std::string* diagnostic = nullptr);
    bool Present(FRHITexture& hdrInput, FRenderTarget& outputTarget,
                 const FRenderQuality& quality, int expectedWidth, int expectedHeight,
                 std::string* diagnostic = nullptr, const FPostProcessSettings* settings = nullptr,
                 bool copyOnly = false, bool encodeOutput = true, const FPostProcessDraw* filter = nullptr);
    void Shutdown() noexcept;

    bool IsReady() const { return device_ != nullptr; }
    unsigned HDRTexture() const { return hdrTexture_ ? hdrTexture_->NativeHandle() : 0; }
    FRHITexture* HDRResource() const { return hdrTexture_.get(); }
    int Width() const { return width_; }
    int Height() const { return height_; }
    std::uint64_t ResourceRevision() const { return resourceRevision_; }
    std::uint64_t ResourceAllocations() const { return resourceAllocations_; }
    std::uint64_t ReleasedResources() const { return releasedResources_; }
    std::uint64_t ResourceIdentity() const;

private:
    void DeleteCurrentResources() noexcept;
    void ForgetCurrentResources() noexcept;

    // Device-owned pipelines, valid only for this context generation.
    std::map<std::pair<ERHIPixelFormat, unsigned>, FRHIGraphicsPipeline*> formatPipelines_;
    FRHIDevice* device_ = nullptr;
    std::unique_ptr<FRHITexture> hdrTexture_;
    int width_ = 0;
    int height_ = 0;
    std::uint64_t contextGeneration_ = 0;
    std::uint64_t resourceRevision_ = 0;
    std::uint64_t resourceAllocations_ = 0;
    std::uint64_t releasedResources_ = 0;
};
