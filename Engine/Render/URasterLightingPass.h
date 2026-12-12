#pragma once

#include "RHIResources.h"
#include "FEnvironmentIBL.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_set>

struct FRenderQuality;
struct FRenderScene;
struct FRayEffectOutputs;
class UHardwareGBuffer;
class FRHIDevice;
class FRHICommandList;
struct FShadowParameters;
enum class ERasterLightingStage { Indirect = 1, Direct, ShadowProjection = 4, SunProjection };

struct FRasterLightingPassStats
{
    std::uint64_t resourceAllocations = 0;
    std::uint64_t releasedResources = 0;
    std::uint64_t lightingPasses = 0;
    std::uint64_t environmentTextureUploads = 0;
    std::uint64_t environmentTextureUploadFailures = 0;
    std::size_t pointLightLimit = 0;
    std::size_t uploadedPointLights = 0;
    std::size_t truncatedPointLights = 0;
    std::uint64_t overflowWarnings = 0;
};

class URasterLightingPass
{
public:
    URasterLightingPass() = default;
    ~URasterLightingPass() noexcept;
    URasterLightingPass(const URasterLightingPass&) = delete;
    URasterLightingPass& operator=(const URasterLightingPass&) = delete;

    bool Init(std::uint64_t contextGeneration, FRHIDevice& device,
              std::string* diagnostic = nullptr);
    bool PrepareEnvironment(const FRenderScene& scene,
                            std::uint64_t contextGeneration,
                            std::string* diagnostic = nullptr,
                            bool prepareIBL = false);
    bool Render(const FRenderScene& scene, const FRenderQuality& quality,
                const UHardwareGBuffer& gbuffer, FRHITexture& target,
                FRHIDevice& device, FRHICommandList& commands, ERasterLightingStage stage,
                std::string* diagnostic = nullptr, const FShadowParameters* shadow = nullptr,
                FRHITexture* shadowMask = nullptr, FRHITexture* giRadiance = nullptr,
                bool hasRayReflections = false);
    bool RenderReflections(const UHardwareGBuffer& gbuffer, FRHITexture& target,
                           const FRayEffectOutputs& effects, FRHIDevice& device,
                           FRHICommandList& commands, std::string* diagnostic = nullptr);
    void Shutdown() noexcept;

    bool IsReady() const { return initialized_; }
    unsigned EnvironmentTexture() const { return environmentTexture_ ? environmentTexture_->NativeHandle() : 0; }
    FRHITexture* EnvironmentResource() const { return environmentTexture_.get(); }
    FEnvironmentIBLTextures IBLTextures() const { return ibl_.Textures(); }
    std::uint64_t EnvironmentRevision() const { return environmentRevision_; }
    FRasterLightingPassStats Stats() const;
    const std::string& IBLFallbackReason() const { return iblFallbackReason_; }
    void InjectNextIBLBakeFailureForTesting() { failNextIBLBakeForTesting_ = true; }
    void InjectNextEnvironmentTextureUploadFailureForTesting() {
        failNextEnvironmentTextureUploadForTesting_ = true;
    }

private:
    bool LoadEnvironmentTexture(const std::string& path,
                                std::uint64_t contextGeneration,
                                std::string* diagnostic);
    void DeleteCurrentResources() noexcept;
    void ForgetCurrentResources() noexcept;

    bool initialized_ = false;
    std::unique_ptr<FRHITexture> environmentTexture_;
    FEnvironmentIBL ibl_;
    std::string iblFallbackReason_;
    FRHIDevice* device_ = nullptr;
    std::uint64_t contextGeneration_ = 0;
    std::string environmentPath_;
    std::uint64_t environmentStamp_ = 0;
    std::uint64_t environmentRevision_ = 0;
    int pointLightLimit_ = 0;
    FRasterLightingPassStats stats_;
    std::unordered_set<std::uint64_t> overflowWarnings_;
    bool failNextEnvironmentTextureUploadForTesting_ = false;
    bool failNextIBLBakeForTesting_ = false;
};
