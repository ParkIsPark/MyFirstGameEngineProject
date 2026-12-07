#pragma once

#include "FRenderOutputs.h"

#include <cstdint>
#include <memory>
#include <string>

struct FRenderQuality;
class FRenderTarget;
class UHardwareGBuffer;
class FRHIDevice;
class FRHICommandList;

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

    bool Init(std::uint64_t contextGeneration, std::string* diagnostic = nullptr);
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
                      std::string* diagnostic = nullptr);
    bool Present(const FRenderOutputView& hdrInput,
                 FRenderTarget& outputTarget,
                 const FRenderQuality& quality,
                 std::string* diagnostic = nullptr);
    bool Present(const FRenderOutputView& hdrInput,
                 FRenderTarget& outputTarget,
                 const FRenderQuality& quality,
                 int expectedWidth, int expectedHeight,
                 std::string* diagnostic = nullptr);
    void Shutdown() noexcept;

    bool IsReady() const { return presentationProgram_ != 0; }
    unsigned HDRTexture() const { return hdrTexture_; }
    unsigned Framebuffer() const { return framebuffer_; }
    int Width() const { return width_; }
    int Height() const { return height_; }
    std::uint64_t ResourceRevision() const { return resourceRevision_; }
    std::uint64_t ResourceAllocations() const { return resourceAllocations_; }
    std::uint64_t ReleasedResources() const { return releasedResources_; }
    std::uint64_t ResourceIdentity() const;

private:
    void DeleteCurrentResources() noexcept;
    void ForgetCurrentResources() noexcept;

    std::shared_ptr<FRHIDevice> compatibilityDevice_;
    unsigned presentationProgram_ = 0;
    int presentationExposure_ = -1;
    int presentationDepthView_ = -1;
    unsigned fullscreenVAO_ = 0;
    unsigned framebuffer_ = 0;
    unsigned hdrTexture_ = 0;
    int width_ = 0;
    int height_ = 0;
    std::uint64_t contextGeneration_ = 0;
    std::uint64_t resourceRevision_ = 0;
    std::uint64_t resourceAllocations_ = 0;
    std::uint64_t releasedResources_ = 0;
};
