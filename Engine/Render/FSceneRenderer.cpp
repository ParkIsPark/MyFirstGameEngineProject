#include "FSceneRenderer.h"

#include "ACamera.h"
#include "IRayTracingBackend.h"
#include "FRenderHistory.h"
#include "FRenderMath.h"
#include "FOpenGLDevice.h"
#include "FOpenGLCommandList.h"
#include "UHardwareGBuffer.h"
#include "UHardwareRasterizer.h"
#include "UHybridPresentationPass.h"
#include "URasterLightingPass.h"
#include "URayEffectsReconstruction.h"
#include "UGL33RayTracingBackend.h"
#include "UGPUMeshCache.h"
#include "UWorld.h"

#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{
class FHardwareWorldRenderExecutor final : public IWorldRenderExecutor
{
public:
    FHardwareWorldRenderExecutor(std::unique_ptr<FOpenGLDevice>& device, UGPUMeshCache& meshCache,
                                 UHardwareGBuffer& gbuffer,
                                 UHardwareRasterizer& rasterizer,
                                 URasterLightingPass& lighting,
                                 UHybridPresentationPass& presentation,
                                 FRayEffectsScheduler& rayEffects,
                                 URayEffectsReconstruction& reconstruction,
                                 FTemporalSequence& temporalSequence,
                                 FWorldRendererStats& stats)
        : device_(device), meshCache_(meshCache), gbuffer_(gbuffer), rasterizer_(rasterizer),
          lighting_(lighting), presentation_(presentation), rayEffects_(rayEffects),
          reconstruction_(reconstruction), temporalSequence_(temporalSequence),
          stats_(stats)
    {
    }

    void Init() override
    {
        std::string diagnostic;
        const std::uint64_t generation = ActiveRenderTargetContextGeneration();
        if (!device_ || device_->ContextGeneration() != generation) {
            meshCache_.SetDevice(nullptr);
            presentation_.Shutdown();
            lighting_.Shutdown();
            rasterizer_.Shutdown();
            device_ = std::make_unique<FOpenGLDevice>(generation);
        }
        meshCache_.SetDevice(device_.get());
        if (!rasterizer_.Init(*device_, generation, &diagnostic) ||
            !lighting_.Init(generation, *device_, &diagnostic) ||
            !presentation_.Init(generation, *device_, &diagnostic)) {
            presentation_.Shutdown();
            lighting_.Shutdown();
            rasterizer_.Shutdown();
            meshCache_.SetDevice(nullptr);
            device_.reset();
            throw std::runtime_error(diagnostic.empty()
                ? "Hardware renderer initialization failed" : diagnostic);
        }
    }

    bool RequiresOpenGLTargetBinding() const override { return true; }

    bool Execute(const FWorldRenderRequest& request) override
    {
        const auto generation=request.target.ContextGeneration();
        if (!device_ || device_->ContextGeneration()!=generation) {
            meshCache_.SetDevice(nullptr);
            rasterizer_.Shutdown(); device_=std::make_unique<FOpenGLDevice>(generation);
            meshCache_.SetDevice(device_.get());
            std::string diagnostic;
            if (!rasterizer_.Init(*device_, generation, &diagnostic) ||
                !lighting_.Init(generation, *device_, &diagnostic) ||
                !presentation_.Init(generation, *device_, &diagnostic)) {
                LogFailure(diagnostic);
                presentation_.Shutdown();
                lighting_.Shutdown();
                rasterizer_.Shutdown();
                meshCache_.SetDevice(nullptr);
                device_.reset();
                return false;
            }
        }
        FPassContext frame{request, generation};
        frame.commands = std::make_unique<FOpenGLCommandList>(generation);
        for (ERenderPass pass : request.passPlan) {
            bool ok = false;
            switch (pass) {
            case ERenderPass::DepthPrePass: ok = RunDepthPrePass(frame); break;
            case ERenderPass::HardwareGBuffer: ok = RunBasePass(frame); break;
            case ERenderPass::RasterLighting: ok = RunLighting(frame); break;
            case ERenderPass::RayTracedEffects: frame.commands.reset(); ok = RunRayEffects(frame); break;
            case ERenderPass::Composite: ok = RunComposite(frame); break;
            }
            if (!ok) return false;
        }
        return true;
    }

private:
    struct FPassContext {
        const FWorldRenderRequest& request;
        std::uint64_t generation;
        std::string diagnostic;
        std::unique_ptr<FOpenGLCommandList> commands;
        FRasterLightingOutput rasterOutput;
        FRayEffectOutputs rayOutputs;
    };
    void LogFailure(const std::string& diagnostic) const {
        if (!diagnostic.empty()) std::cerr << "[Renderer] " << diagnostic << '\n';
    }
    bool RunDepthPrePass(FPassContext& frame) {
        const auto& request = frame.request;
        meshCache_.BeginFrame();
        if (!lighting_.PrepareEnvironment(request.scene, frame.generation, &frame.diagnostic) ||
            !gbuffer_.Resize(request.internalWidth, request.internalHeight, frame.generation) ||
            !rasterizer_.RenderDepthPrePass(request.scene, meshCache_, gbuffer_, frame.generation, *device_, *frame.commands, &frame.diagnostic)) {
            meshCache_.ReleaseUnused(); LogFailure(frame.diagnostic); return false;
        }
        return true;
    }
    bool RunBasePass(FPassContext& frame) {
        const auto& request = frame.request;
        const bool ok = rasterizer_.RenderBasePass(request.scene, request.quality, meshCache_, gbuffer_, frame.generation, *device_, *frame.commands, &frame.diagnostic);
        meshCache_.ReleaseUnused();
        if (!ok) { LogFailure(frame.diagnostic); return false; }
        ++stats_.hardwareGBufferPasses;
        return true;
    }
    bool RunLighting(FPassContext& frame) {
        const auto& request = frame.request;
        if (!lighting_.Render(request.scene, request.quality, gbuffer_, frame.generation, frame.rasterOutput, *device_, *frame.commands, &frame.diagnostic)) {
            LogFailure(frame.diagnostic); return false;
        }
        ++stats_.rasterLightingPasses;
        if (std::find(request.passPlan.begin(), request.passPlan.end(), ERenderPass::RayTracedEffects) == request.passPlan.end()) {
            temporalSequence_.Reset(); reconstruction_.Reset(); stats_.temporalFrameIndex = 0;
        }
        return true;
    }
    bool RunRayEffects(FPassContext& frame) {
        const auto& request = frame.request;
        if (request.quality.depthView) {
            temporalSequence_.Reset(); reconstruction_.Reset(); stats_.temporalFrameIndex = 0;
            return true;
        }
        const ERayTracingBackend signatureBackend = rayEffects_.ActiveKind() == ERayTracingBackend::Auto
            ? request.backendSelection.selected : rayEffects_.ActiveKind();
        const std::uint64_t signature = BuildRenderHistorySignature(
            request.scene, request.features, request.quality, request.internalWidth,
            request.internalHeight, signatureBackend, frame.generation, lighting_.EnvironmentRevision());
        const FTemporalFrame temporal = temporalSequence_.Begin(signature, static_cast<std::uint32_t>(request.quality.temporalFrames));
        stats_.temporalFrameIndex = temporal.frameIndex;
        FRayEffectInputs rayInputs;
        rayInputs.gbuffer = &gbuffer_; rayInputs.scene = &request.scene;
        rayInputs.rasterLighting = &frame.rasterOutput; rayInputs.features = request.features;
        rayInputs.quality = request.quality; rayInputs.environmentTexture = lighting_.EnvironmentTexture();
        rayInputs.width = request.internalWidth; rayInputs.height = request.internalHeight;
        rayInputs.historySignature = signature; rayInputs.frameIndex = temporal.frameIndex;
        rayInputs.contextGeneration = frame.generation;
        rayEffects_.Execute(rayInputs, request.backendSelection, frame.rayOutputs);
        stats_.activeRayBackend = rayEffects_.ActiveKind(); stats_.backendReason = rayEffects_.BackendReason();
        if (rayEffects_.ActiveKind() == ERayTracingBackend::Auto ||
            (!frame.rayOutputs.shadowedDirectTarget && !frame.rayOutputs.globalIlluminationTarget && !frame.rayOutputs.opticalContributionTarget)) {
            temporalSequence_.Reset(); reconstruction_.Reset(); stats_.temporalFrameIndex = 0;
        } else {
            FRayEffectOutputs reconstructed;
            if (reconstruction_.Reconstruct(gbuffer_, frame.rayOutputs, temporal, request.quality, frame.generation, reconstructed, &frame.diagnostic))
                frame.rayOutputs = reconstructed;
            else { reconstruction_.Reset(); temporalSequence_.Reset(); stats_.temporalFrameIndex = 0; LogFailure(frame.diagnostic); }
        }
        return true;
    }
    bool RunComposite(FPassContext& frame) {
        const auto& request = frame.request;
        if (!presentation_.Resize(request.internalWidth, request.internalHeight, frame.generation, &frame.diagnostic)) {
            LogFailure(frame.diagnostic); return false;
        }
        frame.commands.reset();
        FRenderOutputView presentationInput;
        if (request.quality.depthView) presentationInput = frame.rasterOutput.environmentAmbientTarget;
        else {
            FOpenGLCommandList commands(frame.generation);
            if (!presentation_.CompositeHDR(gbuffer_, frame.rasterOutput, frame.rayOutputs, request.quality, presentationInput, *device_, commands, &frame.diagnostic)) {
                LogFailure(frame.diagnostic); return false;
            }
        }
        if (!presentation_.Present(presentationInput, request.target, request.quality, &frame.diagnostic)) {
            LogFailure(frame.diagnostic); return false;
        }
        ++stats_.compositePasses;
        return true;
    }

    std::unique_ptr<FOpenGLDevice>& device_;
    UGPUMeshCache& meshCache_;
    UHardwareGBuffer& gbuffer_;
    UHardwareRasterizer& rasterizer_;
    URasterLightingPass& lighting_;
    UHybridPresentationPass& presentation_;
    FRayEffectsScheduler& rayEffects_;
    URayEffectsReconstruction& reconstruction_;
    FTemporalSequence& temporalSequence_;
    FWorldRendererStats& stats_;
};

class FTargetRestoreGuard
{
public:
    explicit FTargetRestoreGuard(FRenderTarget& target) : target_(target) {}
    ~FTargetRestoreGuard() { target_.End(); }
private:
    FRenderTarget& target_;
};
} // namespace

FSceneRenderer::FSceneRenderer()
    : hardwareUploadAdapter_(std::make_unique<FOpenGLMeshUploadAdapter>()),
      hardwareMeshCache_(std::make_unique<UGPUMeshCache>(*hardwareUploadAdapter_)),
      hardwareGBuffer_(std::make_unique<UHardwareGBuffer>()),
      hardwareRasterizer_(std::make_unique<UHardwareRasterizer>()),
      rasterLightingPass_(std::make_unique<URasterLightingPass>()),
      hybridPresentationPass_(std::make_unique<UHybridPresentationPass>()),
      rayBackendFactory_(std::make_unique<FOpenGLRayTracingBackendFactory>()),
      rayWarningSink_(std::make_unique<FStderrRayEffectsWarningSink>()),
      rayEffectsScheduler_(std::make_unique<FRayEffectsScheduler>(
          *rayBackendFactory_, *rayWarningSink_)),
      rayEffectsReconstruction_(std::make_unique<URayEffectsReconstruction>()),
      temporalSequence_(std::make_unique<FTemporalSequence>())
{
    executor_ = std::make_unique<FHardwareWorldRenderExecutor>(
        renderDevice_, *hardwareMeshCache_, *hardwareGBuffer_, *hardwareRasterizer_,
        *rasterLightingPass_, *hybridPresentationPass_, *rayEffectsScheduler_,
        *rayEffectsReconstruction_, *temporalSequence_, stats_);
}

FSceneRenderer::FSceneRenderer(std::unique_ptr<IWorldRenderExecutor> executor)
    : executor_(std::move(executor))
{
}

FSceneRenderer::~FSceneRenderer()
{
    Shutdown();
}

void FSceneRenderer::Init()
{
    if (initialized_ || !executor_) return;
    executor_->Init();
    initialized_ = true;
}

void FSceneRenderer::Shutdown() noexcept
{
    if (!executor_) return;
    if (rayEffectsScheduler_) rayEffectsScheduler_->Shutdown();
    if (rayEffectsReconstruction_) rayEffectsReconstruction_->Shutdown();
    if (temporalSequence_) temporalSequence_->Reset();
    if (hardwareMeshCache_) hardwareMeshCache_->Clear();
    if (hardwareGBuffer_) hardwareGBuffer_->Release();
    if (rasterLightingPass_) rasterLightingPass_->Shutdown();
    if (hybridPresentationPass_) hybridPresentationPass_->Shutdown();
    if (hardwareRasterizer_) hardwareRasterizer_->Shutdown();
    if (hardwareMeshCache_) hardwareMeshCache_->SetDevice(nullptr);
    renderDevice_.reset();
    executor_->Shutdown();
    initialized_ = false;
    stats_.activeRayBackend = ERayTracingBackend::Auto;
    stats_.backendReason.clear();
}

const FWorldRendererStats& FSceneRenderer::Stats() const
{
    if (hardwareMeshCache_)
    {
        stats_.geometryUploads = hardwareMeshCache_->Stats().uploads;
        stats_.geometryReuploads = hardwareMeshCache_->Stats().reuploads;
        stats_.residentGeometryResources = hardwareMeshCache_->Stats().residentResources;
        stats_.hardwareDrawCalls = hardwareRasterizer_->IndexedDrawCalls();
        stats_.primaryResourceAllocations = hardwareRasterizer_->ResourceAllocations() +
            hardwareGBuffer_->ResourceAllocations() + rasterLightingPass_->Stats().resourceAllocations;
        stats_.primaryReleasedResources = hardwareRasterizer_->ReleasedResources() +
            hardwareGBuffer_->ReleasedResources() + rasterLightingPass_->Stats().releasedResources;
        stats_.primaryResourceIdentity = hardwareRasterizer_->ResourceIdentity() ^
            hardwareGBuffer_->ResourceIdentity();
        stats_.materialTextureUploads = hardwareRasterizer_->MaterialTextureUploads();
        stats_.gbufferResourceRevision = hardwareGBuffer_->ResourceRevision();
        stats_.rasterOutputAllocations = rasterLightingPass_->Stats().outputAllocations;
        stats_.environmentTextureUploads = rasterLightingPass_->Stats().environmentTextureUploads;
        stats_.rasterResourceRevision = rasterLightingPass_->ResourceRevision();
        stats_.rasterResourceIdentity = rasterLightingPass_->ResourceIdentity();
        stats_.presentationResourceAllocations = hybridPresentationPass_->ResourceAllocations();
        stats_.presentationReleasedResources = hybridPresentationPass_->ReleasedResources();
        stats_.presentationResourceRevision = hybridPresentationPass_->ResourceRevision();
        stats_.presentationResourceIdentity = hybridPresentationPass_->ResourceIdentity();
        stats_.liveMaterialTextures = hardwareRasterizer_->OwnedMaterialTextureCount();
        stats_.liveGBufferTextures = hardwareGBuffer_->OwnedTextureCount();
        stats_.liveGBufferFramebuffers = hardwareGBuffer_->Framebuffer() ? 1u : 0u;
        stats_.liveEnvironmentTextures = rasterLightingPass_->EnvironmentTexture() ? 1u : 0u;
        stats_.liveRasterOutputTextures = rasterLightingPass_->OwnedTextureCount();
        stats_.liveRasterFramebuffers = rasterLightingPass_->Framebuffer() ? 1u : 0u;
        stats_.liveHybridHDRTextures = hybridPresentationPass_->HDRTexture() ? 1u : 0u;
        stats_.liveHybridFramebuffers = hybridPresentationPass_->Framebuffer() ? 1u : 0u;
        const auto& ray = rayEffectsScheduler_->Stats();
        stats_.rayResourceAllocations = ray.resourceAllocations;
        stats_.rayReleasedResources = ray.releasedResources;
        stats_.raySceneUploadAttempts = ray.sceneUploadAttempts;
        stats_.rayBLASUploadAttempts = ray.blasUploadAttempts;
        stats_.rayInstanceUploadAttempts = ray.instanceUploadAttempts;
        stats_.rayMaterialUploadAttempts = ray.materialUploadAttempts;
        stats_.rayOutputAllocationAttempts = ray.outputAllocationAttempts;
        stats_.rayBufferUploadCalls = ray.bufferUploadCalls;
        stats_.rayTextureUploadCalls = ray.textureUploadCalls;
        stats_.rayFactoryCalls = ray.factoryCalls;
        stats_.rayBackendInitializations = ray.backendInitializations;
        stats_.rayBackendCalls = ray.backendCalls;
        stats_.rayDraws = ray.rayDraws;
        stats_.rayDispatches = ray.rayDispatches;
        stats_.rayMemoryBarriers = ray.memoryBarriers;
        stats_.raySceneUploads = ray.sceneUploads;
        stats_.rayBLASUploads = ray.blasUploads;
        stats_.rayInstanceUploads = ray.instanceUploads;
        stats_.rayMaterialUploads = ray.materialUploads;
        stats_.rayOutputAllocations = ray.outputAllocations;
        const auto* backend = rayEffectsScheduler_->ActiveBackend();
        stats_.liveRayOutputTextures = backend ? backend->Stats().ownedOutputTextures : 0u;
        stats_.liveRayBLAS = backend ? backend->Stats().residentBLAS : 0u;
        const auto& reconstruction = rayEffectsReconstruction_->Stats();
        stats_.reconstructionResourceAllocations = reconstruction.resourceAllocations;
        stats_.reconstructionReleasedResources = reconstruction.releasedResources;
        stats_.reconstructionPasses = reconstruction.reconstructionPasses;
        stats_.liveReconstructionTextures = reconstruction.ownedTextures;
        stats_.liveReconstructionFramebuffers = reconstruction.ownedFramebuffers;
    }
    return stats_;
}

bool FSceneRenderer::Render(UWorld& world,
                            const ACamera& camera,
                            FRenderTarget& target,
                            const FRenderFeatures& features,
                            const FRenderQuality& quality,
                            const FBackendSelection& backendSelection,
                            std::uint64_t expectedContextGeneration,
                            const FSceneViewOptions* viewOptions)
{
    const std::uint64_t generation = expectedContextGeneration == 0
        ? target.ContextGeneration() : expectedContextGeneration;
    if (!executor_ || !target.IsValidForContext(generation)) return false;

    const FRenderScene scene = ExtractRenderScene(world, camera, viewOptions);
    FRenderFeatures normalized = features;
    normalized.hardwareRaster = true;
    if (scene.shadingModel != ERenderShadingModel::Phong) normalized.rayTracing = false;
    FRenderFeatures effective = normalized;
    if (!backendSelection.rayTracingEnabled) effective.rayTracing = false;
    const std::vector<ERenderPass> passPlan = BuildRenderPipelinePlan(effective);
    stats_.activeRayBackend = ERayTracingBackend::Auto;
    stats_.backendReason = !normalized.rayTracing ? "Ray tracing master is off" :
        (!backendSelection.fallbackReason.empty() ? backendSelection.fallbackReason :
         "No secondary ray effects requested");
    const FRenderQuality sanitizedQuality = SanitizeRenderQuality(quality);
    const FInternalRenderSize internalSize = ResolveInternalRenderSize(
        target.Width(), target.Height(), sanitizedQuality.ssaa,
        std::numeric_limits<int>::max());
    if (internalSize.width == 0 || internalSize.height == 0) return false;
    stats_.outputWidth = target.Width();
    stats_.outputHeight = target.Height();
    stats_.internalWidth = internalSize.width;
    stats_.internalHeight = internalSize.height;
    FWorldRenderRequest request{
        scene, target, normalized, sanitizedQuality,
        internalSize.width, internalSize.height, backendSelection, passPlan,
    };

    if (!executor_->RequiresOpenGLTargetBinding()) return executor_->Execute(request);
    if (!target.Begin()) return false;
    FTargetRestoreGuard restore(target);
    return executor_->Execute(request);
}
