#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include "RHIResources.h"
#include "FRHIDevice.h"
#include "FRHICommandList.h"

enum class EHardwareGBufferSemantic : unsigned
{
    PositionCoverage = 0,
    GeometricNormal = 1,
    ShadingNormalModel = 2,
    AlbedoShininess = 3,
    SpecularMirror = 4,
    Identity = 5,
    PrecomputedLighting = 6,
    Emissive = 7,
    Count = 8,
};
// Backend-neutral logical G-buffer.
class UHardwareGBuffer
{
public:
    UHardwareGBuffer() = default;
    ~UHardwareGBuffer() noexcept;
    UHardwareGBuffer(const UHardwareGBuffer&) = delete;
    UHardwareGBuffer& operator=(const UHardwareGBuffer&) = delete;

    bool Resize(int width, int height, std::uint64_t contextGeneration);
    static FRHITextureDesc PooledColorDesc(unsigned index, int width, int height);
    static FRHITextureDesc PooledDepthDesc(int width, int height);
    bool BindPooled(FRHITexture* const* colors, FRHITexture* depth, int width, int height, std::uint64_t generation, FRHIDevice& device);
    bool BindForGeometry();
    void EndGeometry() noexcept;
    void Clear();
    void Release() noexcept;

    bool IsComplete() const { return complete_; }
    int Width() const { return width_; }
    int Height() const { return height_; }
    std::uint64_t ContextGeneration() const { return contextGeneration_; }
    std::uint64_t ResourceRevision() const { return resourceRevision_; }
    std::uint64_t ResourceAllocations() const { return resourceAllocations_; }
    std::uint64_t ReleasedResources() const { return releasedResources_; }
    std::uint64_t ResourceIdentity() const;
    std::size_t OwnedTextureCount() const;
    FRHITexture* ColorTexture(unsigned index) const {
        return index < ColorTextureCount ? (borrowed_ ? borrowedColors_[index] : colorResources_[index].get()) : nullptr;
    }
    FRHITexture* DepthTexture() const { return borrowed_ ? borrowedDepth_ : depthResource_.get(); }
    FRHITexture* TextureResource(EHardwareGBufferSemantic semantic) const { return ColorTexture(static_cast<unsigned>(semantic)); }
    FRHITexture* DepthResource() const { return DepthTexture(); }

private:
    static constexpr std::size_t ColorTextureCount =
        static_cast<std::size_t>(EHardwareGBufferSemantic::Count);

    void DeleteCurrentResources() noexcept;
    void ForgetCurrentResources() noexcept;

    std::unique_ptr<FRHIDevice> ownedDevice_;
    FRHIDevice* device_ = nullptr;
    std::unique_ptr<FRHICommandList> boundCommands_;
    std::unique_ptr<FRHITexture> colorResources_[ColorTextureCount];
    std::unique_ptr<FRHITexture> depthResource_;
    FRHITexture* borrowedColors_[ColorTextureCount] = {};
    FRHITexture* borrowedDepth_ = nullptr;
    std::uint64_t borrowedColorIds_[ColorTextureCount] = {};
    std::uint64_t borrowedDepthId_ = 0;
    bool borrowed_ = false;
    int width_ = 0;
    int height_ = 0;
    std::uint64_t contextGeneration_ = 0;
    std::uint64_t resourceRevision_ = 0;
    std::uint64_t resourceAllocations_ = 0;
    std::uint64_t releasedResources_ = 0;
    bool complete_ = false;
    bool boundForGeometry_ = false;
};
