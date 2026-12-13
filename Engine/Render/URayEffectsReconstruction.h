#pragma once

#include "FRenderHistory.h"
#include "FRenderOutputs.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

struct FRenderQuality;
class UHardwareGBuffer;
class FRHIDevice;
class FRHICommandList;
class FRHITexture;

struct FRayEffectsReconstructionStats
{
    std::uint64_t resourceAllocations = 0;
    std::uint64_t releasedResources = 0;
    std::uint64_t reconstructionPasses = 0;
    std::size_t ownedTextures = 0;
    std::size_t ownedFramebuffers = 0;
};

class URayEffectsReconstruction
{
public:
    URayEffectsReconstruction();
    ~URayEffectsReconstruction() noexcept;
    URayEffectsReconstruction(const URayEffectsReconstruction&) = delete;
    URayEffectsReconstruction& operator=(const URayEffectsReconstruction&) = delete;

    bool Reconstruct(const UHardwareGBuffer& gbuffer,
                     const FRayEffectOutputs& raw,
                     const FTemporalFrame& frame,
                     const FRenderQuality& quality,
                     std::uint64_t contextGeneration,
                     FRayEffectOutputs& reconstructed,
                     std::string* diagnostic = nullptr);
    bool Reconstruct(const UHardwareGBuffer& gbuffer,
                     const FRayEffectOutputs& raw,
                     const FTemporalFrame& frame,
                     const FRenderQuality& quality,
                     std::uint64_t contextGeneration,
                     FRayEffectOutputs& reconstructed,
                     FRHIDevice& device, FRHICommandList& commands,
                     std::string* diagnostic = nullptr);
#ifdef ENGINE_TEST_HOOKS
    FRHITexture* TemporalRayForTesting(bool shadow, unsigned slot) const {
        return historyValid_ ? (shadow ? shadowHistory_[slot] : giHistory_[slot]).get() : nullptr;
    }
    FRHITexture* FilteredGIForTesting() const { return historyValid_ ? scratch_[2].get() : nullptr; }
#endif
    void InjectNextFailureForTesting() { failNextReconstructionForTesting_ = true; }
    void Reset() noexcept;
    void Shutdown() noexcept;
    const FRayEffectsReconstructionStats& Stats() const { return stats_; }

private:
    bool EnsureResources(int width, int height, std::uint64_t contextGeneration, FRHIDevice& device,
                         std::string* diagnostic);
    void DeleteCurrentResources() noexcept;
    void ForgetCurrentResources() noexcept;

    std::unique_ptr<FRHIDevice> legacyDevice_;
    FRHIDevice* device_ = nullptr;
    std::unique_ptr<FRHITexture> shadowHistory_[2];
    std::unique_ptr<FRHITexture> giHistory_[2];
    std::unique_ptr<FRHITexture> opticalHistory_[2];
    std::unique_ptr<FRHITexture> scratch_[4];
    int width_ = 0;
    int height_ = 0;
    std::uint64_t contextGeneration_ = 0;
    bool historyValid_ = false;
    bool failNextReconstructionForTesting_ = false;
    FRayEffectsReconstructionStats stats_;
};
