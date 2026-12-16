#pragma once

#include "FGraphicsCapabilities.h"
#include "FRenderFeatures.h"
#include "FRenderPipelinePlan.h"
#include "FRenderQuality.h"
#include "FRenderScene.h"
#include "FRenderTarget.h"

#include <cstdint>
#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <vector>

class ACamera;
class FSceneRayBackendFactory;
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
struct FRayHistoryView;
class UWorld;
struct FSceneViewOptions;

struct FViewportPickRequest {
    float x = 0, y = 0;
    std::uint64_t worldId = 0;
    std::atomic<bool> ready{false};
    std::atomic<bool> submitted{false};
    bool ok = false;
    std::uintptr_t owner = 0;
    std::uintptr_t component = 0;
};

struct FWidgetDrawList;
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
#ifdef ENGINE_TEST_HOOKS
    bool testPostProcessCopy = false;
    FRHITexture* testPostProcessInput = nullptr;
#endif
    std::shared_ptr<FViewportPickRequest> pick;
    std::shared_ptr<const FWidgetDrawList> widgets;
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
    // Culled command counts are for the most recent frame.
    std::uint64_t shadowCulledDraws = 0;
    std::uint64_t sunShadowCulledDraws = 0;
    std::array<std::uint64_t, 6> pointShadowCulledDrawsByFace{};
    std::uint64_t geometryUploads = 0;
    std::uint64_t geometryReuploads = 0;
    std::uint64_t primaryResourceAllocations = 0;
    std::uint64_t primaryReleasedResources = 0;
    std::uint64_t primaryResourceIdentity = 0;
    std::uint64_t materialTextureUploads = 0;
    std::uint64_t gbufferResourceRevision = 0;
    std::uint64_t environmentTextureUploads = 0;
    std::uint64_t presentationResourceAllocations = 0;
    std::uint64_t presentationReleasedResources = 0;
    std::uint64_t presentationResourceRevision = 0;
    std::uint64_t presentationResourceIdentity = 0;
    std::uint64_t hardwareGBufferPasses = 0;
    std::uint64_t rasterLightingPasses = 0;
    std::uint64_t presentPasses = 0;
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
    std::uint64_t rayBLASBuilds = 0;
    std::uint64_t rayBLASRebuilds = 0;
    std::uint64_t rayBLASReleases = 0;
    std::uint64_t rayBLASReuses = 0;
    std::uint64_t rayTLASBuilds = 0;
    std::uint64_t rayDisplacementBakes = 0;
    std::uint64_t rayDisplacementBakePreviews = 0;
    std::uint64_t rayDisplacementBakeReductions = 0;
    std::uint64_t rayBLASBuildMicroseconds = 0;
    std::uint64_t rayDisplacementBakeMicroseconds = 0;
    std::uint64_t rayTLASBuildMicroseconds = 0;
    std::uint64_t rayBLASUploadBytes = 0;
    std::uint64_t rayBLASUploadMicroseconds = 0;
    std::uint64_t rayResidentBakedTriangles = 0;
    std::uint64_t rayResidentBLASTriangles = 0;
    std::uint64_t rayResidentBLASNodes = 0;
    std::uint64_t rayResidentBLASBytes = 0;
    std::uint64_t rayMaximumBLASDepth = 0;
    std::uint64_t rayTLASDepth = 0;
    std::uint64_t rayInstanceUploads = 0;
    std::uint64_t rayMaterialUploads = 0;
    std::uint64_t rayOutputAllocations = 0;
    std::uint64_t rayDispatches = 0;
    std::uint64_t rayMemoryBarriers = 0;
    ERayBackendKind activeRayBackend = ERayBackendKind::None;
    std::string backendReason;
    std::string iblFallbackReason;
    // Current live ownership, refreshed by Stats(); target is independently
    // owned by the caller and exposes FRenderTarget::OwnedAttachmentCount().
    std::size_t residentGeometryResources = 0;
    std::size_t culledInstances = 0;
    std::size_t culledDepthDraws = 0, culledBaseDraws = 0, culledTranslucencyDraws = 0;
    std::size_t liveGBufferTextures = 0;
    std::size_t liveGBufferFramebuffers = 0;
    std::size_t liveMaterialTextures = 0;
    std::size_t liveEnvironmentTextures = 0;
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

// A failed or disabled ray pass leaves the raster output visible.
inline std::string DescribeRayTracingStatus(const FRenderFeatures& requested,
                                           const FWorldRendererStats& stats)
{
    if (!requested.rayTracing || stats.activeRayBackend == ERayBackendKind::None)
        return "Hardware Raster | RT Disabled (raster only)";
    return std::string("Hardware Raster | RT On (") + RayBackendName(stats.activeRayBackend) + ")";
}

// Narrow dispatch seam: tests observe one immutable scene extraction and one
// execution request without OpenGL. Production construction selects the
// hardware G-buffer, lighting, and presentation executor.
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
    std::shared_ptr<FViewportPickRequest> pick;
    std::shared_ptr<const FWidgetDrawList> widgets;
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
    void InjectNextRayReconstructionFailureForTesting();
#ifdef ENGINE_TEST_HOOKS
    FRHITexture* FilteredGIForTesting() const;
    FRHITexture* TemporalRayForTesting(bool shadow) const;
    inline static const FRayHistoryView* hitHistoryForTesting = nullptr;
#endif
    void InjectNextIBLBakeFailureForTesting();
    FRHIDevice* Device() const { return comparisonDevice_ ? comparisonDevice_ : renderDevice_.get(); }
    void Init();
    void Shutdown() noexcept;
    bool RenderFinalForComparison(const FRenderScene& scene, FRHITexture& output, const FRenderQuality& quality, std::string& error
#ifdef ENGINE_TEST_HOOKS
                                  , bool testPostProcessCopy = false, FRHITexture* testPostProcessInput = nullptr
#endif
    );
    bool RenderGBufferForComparison(const FRenderScene& scene, int width, int height, std::string& error);
    bool ReadGBufferForComparison(std::vector<std::vector<std::uint8_t>>& attachments, std::string& error);
    std::uint64_t ComparisonGeometryUploads() const;
    FSceneRenderFrame BuildFrame(const UWorld& world, const ACamera& camera, const FSceneRenderFrameInputs& inputs);
    void RenderFrame_RenderThread(FScene* scene, const FSceneRenderFrame& frame);
    void QueuePick(std::shared_ptr<FViewportPickRequest> pick) { nextPick_ = std::move(pick); }
    bool CancelQueuedPick(const std::shared_ptr<FViewportPickRequest>& pick) {
        if (!pick || nextPick_ != pick) return false;
        nextPick_.reset(); return true;
    }

    bool Render(UWorld& world,
                const ACamera& camera,
                FRenderTarget& target,
                const FRenderFeatures& features,
                const FRenderQuality& quality,
                const FBackendSelection& backendSelection,
                std::uint64_t expectedContextGeneration = 0,
                const FSceneViewOptions* viewOptions = nullptr,
                int shadingModel = 2,
                std::shared_ptr<const FWidgetDrawList> widgets = {});
    FWorldRendererStats Stats() const;
    std::uint64_t GetUITextureHandle(FRHITexture& texture) const;

private:
    std::shared_ptr<FViewportPickRequest> nextPick_;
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
    std::unique_ptr<FSceneRayBackendFactory> rayBackendFactory_;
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
