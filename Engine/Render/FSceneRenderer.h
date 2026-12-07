#pragma once

#include "FGraphicsCapabilities.h"
#include "FRenderFeatures.h"
#include "FRenderPipelinePlan.h"
#include "FRenderQuality.h"
#include "FRenderScene.h"
#include "FRenderTarget.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <vector>

class ACamera;
class FOpenGLRayTracingBackendFactory;
class FRayEffectsScheduler;
class FStderrRayEffectsWarningSink;
class FRHIMeshUploadAdapter;
class UGPUMeshCache;
class UHardwareGBuffer;
class UHardwareRasterizer;
class URasterLightingPass;
class UHybridPresentationPass;
class URayEffectsReconstruction;
class FTemporalSequence;
class UWorld;
struct FSceneViewOptions;

struct FWorldRenderRequest
{
    const FRenderScene& scene;
    FRenderTarget& target;
    FRenderFeatures features;
    FRenderQuality quality;
    int internalWidth;
    int internalHeight;
    FBackendSelection backendSelection;
    std::vector<ERenderPass> passPlan;
};

struct FWorldRendererStats
{
    double gameThreadMs = 0, renderThreadMs = 0, overlapMs = 0;
    std::uint64_t renderThreadFrames = 0;
    // Cumulative for this renderer's lifetime, including Shutdown/Init cycles.
    // Indexed BasePass draws only; depth PrePass draws are excluded.
    std::uint64_t hardwareDrawCalls = 0;
    std::uint64_t instancesDrawn = 0;
    std::uint64_t instanceBufferUploads = 0;
    std::uint64_t drawCommandRebuilds = 0;
    std::uint64_t shadowDrawCalls = 0;
    std::uint64_t geometryUploads = 0;
    std::uint64_t geometryReuploads = 0;
    std::uint64_t primaryResourceAllocations = 0;
    std::uint64_t primaryReleasedResources = 0;
    std::uint64_t primaryResourceIdentity = 0;
    std::uint64_t materialTextureUploads = 0;
    std::uint64_t gbufferResourceRevision = 0;
    std::uint64_t rasterOutputAllocations = 0;
    std::uint64_t environmentTextureUploads = 0;
    std::uint64_t rasterResourceRevision = 0;
    std::uint64_t rasterResourceIdentity = 0;
    std::uint64_t presentationResourceAllocations = 0;
    std::uint64_t presentationReleasedResources = 0;
    std::uint64_t presentationResourceRevision = 0;
    std::uint64_t presentationResourceIdentity = 0;
    std::uint64_t hardwareGBufferPasses = 0;
    std::uint64_t rasterLightingPasses = 0;
    std::uint64_t compositePasses = 0;
    int outputWidth = 0;
    int outputHeight = 0;
    int internalWidth = 0;
    int internalHeight = 0;
    // Actual GL work, including rollback; ray*Uploads below are committed transactions.
    std::uint64_t rayResourceAllocations = 0;
    std::uint64_t rayReleasedResources = 0;
    std::uint64_t raySceneUploadAttempts = 0;
    std::uint64_t rayBLASUploadAttempts = 0;
    std::uint64_t rayInstanceUploadAttempts = 0;
    std::uint64_t rayMaterialUploadAttempts = 0;
    std::uint64_t rayOutputAllocationAttempts = 0;
    std::uint64_t rayBufferUploadCalls = 0;
    std::uint64_t rayTextureUploadCalls = 0;
    std::uint64_t rayBackendCalls = 0;
    std::uint64_t rayFactoryCalls = 0;
    std::uint64_t rayBackendInitializations = 0;
    std::uint64_t rayDraws = 0;
    std::uint64_t raySceneUploads = 0;
    std::uint64_t rayBLASUploads = 0;
    std::uint64_t rayInstanceUploads = 0;
    std::uint64_t rayMaterialUploads = 0;
    std::uint64_t rayOutputAllocations = 0;
    std::uint64_t rayDispatches = 0;
    std::uint64_t rayMemoryBarriers = 0;
    ERayTracingBackend activeRayBackend = ERayTracingBackend::Auto;
    std::string backendReason;
    // Current live ownership, refreshed by Stats(); target is independently
    // owned by the caller and exposes FRenderTarget::OwnedAttachmentCount().
    std::size_t residentGeometryResources = 0;
    std::size_t culledInstances = 0;
    std::size_t liveGBufferTextures = 0;
    std::size_t liveGBufferFramebuffers = 0;
    std::size_t liveMaterialTextures = 0;
    std::size_t liveEnvironmentTextures = 0;
    std::size_t liveRasterOutputTextures = 0;
    std::size_t liveRasterFramebuffers = 0;
    std::size_t liveHybridHDRTextures = 0;
    std::size_t liveHybridFramebuffers = 0;
    std::size_t liveRayOutputTextures = 0;
    std::size_t liveRayBLAS = 0;
    std::uint64_t reconstructionResourceAllocations = 0;
    std::uint64_t reconstructionReleasedResources = 0;
    std::uint64_t reconstructionPasses = 0;
    std::size_t liveReconstructionTextures = 0;
    std::size_t liveReconstructionFramebuffers = 0;
    std::uint32_t temporalFrameIndex = 0;
    std::uint64_t cpuFramebufferGenerations = 0;
    std::uint64_t cpuReadbacks = 0;
    std::uint64_t cpuFramebufferUploads = 0;
};

// GL-free view-model used by both Editor surfaces. Auto in activeRayBackend
// means no effective effects; requested intent must not advertise success.
inline std::string DescribeRayTracingStatus(const FRenderFeatures& requested,
                                           const FWorldRendererStats& stats)
{
    const auto name = [](ERayTracingBackend backend) {
        return backend == ERayTracingBackend::ComputeGL43 ? "Compute" :
            backend == ERayTracingBackend::CompatibleGL33 ? "Compatible" : "Auto";
    };
    const bool enabled = requested.rayTracing &&
        stats.activeRayBackend != ERayTracingBackend::Auto;
    return std::string("Hardware Raster | RT ") + (enabled ? "On (" : "Disabled (") +
        (enabled ? name(stats.activeRayBackend) : "raster only") + ") | requested " +
        (requested.rayTracing ? name(requested.rayTracingBackend) : "Off");
}

// Narrow dispatch seam: tests observe one immutable scene extraction and one
// execution request without OpenGL. Production construction selects the
// hardware G-buffer, raster-lighting, and composite executor.
class FRHIDevice;
class IWorldRenderExecutor
{
public:
    virtual ~IWorldRenderExecutor() = default;
    virtual void Init() {}
    virtual void Shutdown() noexcept {}
    virtual bool Execute(const FWorldRenderRequest& request) = 0;
    virtual bool ExecuteGBufferForComparison(const FRenderScene&, FRHIDevice&, std::string& error) { error = "comparison unavailable on this executor"; return false; }
};

class FRHITexture;
class FRDGResourcePool;
class FScene;

struct FSceneRenderFrameInputs {
    FRenderTarget* target = nullptr;
    FRenderFeatures features;
    FRenderQuality quality;
    FBackendSelection backendSelection;
    std::uint64_t expectedContextGeneration = 0;
    const FSceneViewOptions* viewOptions = nullptr;
    int shadingModel = 2;
    ELegacyRendererOverride developerRoute = ELegacyRendererOverride::None;
};
struct FSceneRenderFrame {
    FRenderScene scene;
    FRenderTarget* target = nullptr;
    int targetWidth = 0, targetHeight = 0;
    FRenderFeatures features;
    FRenderQuality quality;
    FBackendSelection backendSelection;
    std::uint64_t expectedContextGeneration = 0;
    std::unordered_set<std::uintptr_t> hiddenActors;
    std::vector<std::shared_ptr<Material>> ownedOverrides;
    ELegacyRendererOverride developerRoute = ELegacyRendererOverride::None;
    std::shared_ptr<bool> result;
};

class FSceneRenderer
{
public:
    FSceneRenderer();
    // The caller owns the device and keeps it alive through Shutdown.
    explicit FSceneRenderer(FRHIDevice& device);
    explicit FSceneRenderer(std::unique_ptr<IWorldRenderExecutor> executor);
    ~FSceneRenderer();
    FSceneRenderer(const FSceneRenderer&) = delete;
    FSceneRenderer& operator=(const FSceneRenderer&) = delete;

    void SetDevice(FRHIDevice& device);
    FRHIDevice* Device() const { return comparisonDevice_ ? comparisonDevice_ : renderDevice_.get(); }
    void Init();
    void Shutdown() noexcept;
    bool RenderFinalForComparison(const FRenderScene& scene, FRHITexture& output, const FRenderQuality& quality, std::string& error);
    bool RenderGBufferForComparison(const FRenderScene& scene, int width, int height, std::string& error);
    bool ReadGBufferForComparison(std::vector<std::vector<std::uint8_t>>& attachments, std::string& error);
    std::uint64_t ComparisonGeometryUploads() const;
    FSceneRenderFrame BuildFrame(const UWorld& world, const ACamera& camera, const FSceneRenderFrameInputs& inputs);
    void RenderFrame_RenderThread(FScene* scene, const FSceneRenderFrame& frame);

    bool Render(UWorld& world,
                const ACamera& camera,
                FRenderTarget& target,
                const FRenderFeatures& features,
                const FRenderQuality& quality,
                const FBackendSelection& backendSelection,
                std::uint64_t expectedContextGeneration = 0,
                const FSceneViewOptions* viewOptions = nullptr,
                int shadingModel = 2);
    FWorldRendererStats Stats() const;
    std::uint64_t GetUITextureHandle(FRHITexture& texture) const;

private:
    std::unique_ptr<IWorldRenderExecutor> executor_;
    std::unique_ptr<FRHIDevice> renderDevice_;
    FRHIDevice* comparisonDevice_ = nullptr;
    std::unique_ptr<FRHITexture> comparisonColors_[8];
    std::unique_ptr<FRHITexture> comparisonDepth_;
    std::uint64_t framebufferAllocationsBeforeDevice_=0, framebufferReleasesBeforeDevice_=0;
    std::unique_ptr<FRDGResourcePool> graphPool_;
    // Shared hardware path resources. The injected-executor constructor leaves
    // these empty so GL-free routing tests retain their narrow seam.
    std::unique_ptr<FRHIMeshUploadAdapter> hardwareUploadAdapter_;
    std::unique_ptr<UGPUMeshCache> hardwareMeshCache_;
    std::unique_ptr<UHardwareGBuffer> hardwareGBuffer_;
    std::unique_ptr<UHardwareRasterizer> hardwareRasterizer_;
    std::unique_ptr<URasterLightingPass> rasterLightingPass_;
    std::unique_ptr<UHybridPresentationPass> hybridPresentationPass_;
    std::unique_ptr<FOpenGLRayTracingBackendFactory> rayBackendFactory_;
    std::unique_ptr<FStderrRayEffectsWarningSink> rayWarningSink_;
    std::unique_ptr<FRayEffectsScheduler> rayEffectsScheduler_;
    std::unique_ptr<URayEffectsReconstruction> rayEffectsReconstruction_;
    std::unique_ptr<FTemporalSequence> temporalSequence_;
    bool initialized_ = false;
    mutable FWorldRendererStats stats_;
    mutable std::mutex publishedStatsMutex_;
    FWorldRendererStats publishedStats_;
    void PublishStats();
};
