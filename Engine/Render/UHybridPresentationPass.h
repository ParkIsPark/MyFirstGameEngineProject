#pragma once

#include "FRenderOutputs.h"
#include "RHIResources.h"

#include <cstdint>
#include <memory>
#include <string>

struct FRenderQuality;
class FRenderTarget;
class UHardwareGBuffer;
class FRHIDevice;
class FRHICommandList;
class FRHITexture;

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
    bool CompositeHDR(const UHardwareGBuffer& gbuffer,
                      const FRasterLightingOutput& raster,
                      const FRayEffectOutputs& rayEffects,
                      const FRenderQuality& quality,
                      FRenderOutputView& hdrOutput,
                      std::string* diagnostic = nullptr);
    bool CompositeHDR(const UHardwareGBuffer& gbuffer,
                      const FRasterLightingOutput& raster,
                      const FRayEffectOutputs& rayEffects,
                      const FRenderQuality& quality,
                      FRenderOutputView& hdrOutput,
                      FRHIDevice& device, FRHICommandList& commands,
                      std::string* diagnostic = nullptr,
                      FRHITexture* ambientResource = nullptr, FRHITexture* directResource = nullptr);
    bool Present(const FRenderOutputView& hdrInput,
                 FRenderTarget& outputTarget,
                 const FRenderQuality& quality,
                 std::string* diagnostic = nullptr);
    bool Present(const FRenderOutputView& hdrInput,
                 FRenderTarget& outputTarget,
                 const FRenderQuality& quality,
                 int expectedWidth, int expectedHeight,
                 std::string* diagnostic = nullptr, FRHITexture* inputResource = nullptr);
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

    FRHIDevice* device_ = nullptr;
    std::unique_ptr<FRHITexture> hdrTexture_;
    int width_ = 0;
    int height_ = 0;
    std::uint64_t contextGeneration_ = 0;
    std::uint64_t resourceRevision_ = 0;
    std::uint64_t resourceAllocations_ = 0;
    std::uint64_t releasedResources_ = 0;
};
