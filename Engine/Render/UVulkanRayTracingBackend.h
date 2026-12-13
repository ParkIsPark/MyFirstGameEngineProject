#pragma once

#include "IRayTracingBackend.h"
#include "FRaySceneCache.h"
#include "RHIResources.h"
#include <array>

class FRHIDevice;

// The device owns compute pipelines; this backend owns the per-scene resources.
class UVulkanRayTracingBackend final : public IRayTracingBackend
{
public:
#ifdef ENGINE_TEST_HOOKS
    inline static bool bruteForceForTest = false;
    inline static bool skipBakeForTest = false;
    inline static bool disableFeedbackForTest = false;
#endif
    explicit UVulkanRayTracingBackend(FRHIDevice& device);
    ~UVulkanRayTracingBackend() noexcept override;
    bool Init(std::uint64_t generation, std::string* diagnostic = nullptr) override;
    bool RenderEffects(const FRayEffectInputs&, FRayEffectOutputs&,
                       std::string* diagnostic = nullptr) override;
    void Shutdown() noexcept override;
    const FRayTracingBackendStats& Stats() const override { return stats_; }
    const std::vector<std::string>& SceneWarnings() const override { return warnings_; }

private:
    bool ResizeOutputs(int width, int height, unsigned mask, std::string* diagnostic);
    bool UploadScene(const FPackedRayScene&, float anisotropy, std::string* diagnostic);
    void ReleaseResources(bool active) noexcept;

    FRHIDevice& device_;
    FRaySceneCache sceneCache_;
    std::array<FRHIShader*, 2> shaders_{};
    std::array<std::string, 2> shaderErrors_{};
    std::array<std::unique_ptr<FRHIBuffer>, 8> buffers_;
    std::array<std::unique_ptr<FRHITexture>, 3> outputs_;
    std::unique_ptr<FRHITexture> atlas_;
    std::uint64_t generation_ = 0;
    std::uint64_t blasRevision_ = 0, instanceRevision_ = 0, materialRevision_ = 0;
    int width_ = 0, height_ = 0;
    unsigned mask_ = 0;
    float anisotropy_ = 1.0f;
    FRayTracingBackendStats stats_;
    std::vector<std::string> warnings_;
};
