#pragma once

#include "FGraphicsCapabilities.h"
#include "FRaySceneCache.h"
#include "FEnvironmentIBL.h"
#include "FRenderFeatures.h"
#include "FRenderOutputs.h"
#include "FRenderHistory.h"
#include "FRenderQuality.h"

#include <cstdint>
#include <functional>
#include <utility>
#include <memory>
#include <string>
#include <vector>

struct FRenderScene;
class UHardwareGBuffer;

struct FRayEffectInputs
{
    const UHardwareGBuffer* gbuffer = nullptr;
    const FRenderScene* scene = nullptr;
    FRenderFeatures features;
    FRenderQuality quality;
    unsigned environmentTexture = 0;
    FRHITexture* environmentResource = nullptr;
    FEnvironmentIBLTextures ibl;
    int width = 0;
    int height = 0;
    std::uint64_t historySignature = 0;
    std::uint32_t frameIndex = 0;
    FRayHistoryView previous;
    std::uint32_t opticsFrameIndex = 0;
    std::uint64_t contextGeneration = 0;
};
struct FRayTracingBackendStats : FRaySceneCacheStats
{
    // CPU work is observable even if the candidate upload fails.
    void ObserveWork(const FRaySceneCacheStats& cache)
    {
        blasBuilds = cache.blasBuilds;
        blasRebuilds = cache.blasRebuilds;
        blasReleases = cache.blasReleases;
        blasReuses = cache.blasReuses;
        tlasBuilds = cache.tlasBuilds;
        displacementBakes = cache.displacementBakes;
        displacementBakePreviews = cache.displacementBakePreviews;
        displacementBakeReductions = cache.displacementBakeReductions;
        blasBuildMicroseconds = cache.blasBuildMicroseconds;
        displacementBakeMicroseconds = cache.displacementBakeMicroseconds;
        tlasBuildMicroseconds = cache.tlasBuildMicroseconds;
    }
    void CommitCache(const FRaySceneCacheStats& cache)
    {
        static_cast<FRaySceneCacheStats&>(*this) = cache;
    }
    // Actual submitted upload operations/transactions, including failed attempts.
    std::uint64_t sceneUploadAttempts = 0;
    std::uint64_t blasUploadAttempts = 0;
    std::uint64_t instanceUploadAttempts = 0;
    std::uint64_t materialUploadAttempts = 0;
    std::uint64_t outputAllocationAttempts = 0;
    std::uint64_t bufferUploadCalls = 0;
    std::uint64_t textureUploadCalls = 0;
    // scene/blas/instance/material uploads and outputAllocations below are
    // SUCCESSFULLY COMMITTED transactions, not attempted GL work.
    // Actual GL object names created/deleted, including shaders and rollback.
    std::uint64_t resourceAllocations = 0;
    std::uint64_t renderCalls = 0;
    std::uint64_t rayDraws = 0; // Fragment draw submissions only; compute uses rayDispatches.
    std::uint64_t rayDispatches = 0;
    std::uint64_t memoryBarriers = 0;
    std::uint64_t sceneUploads = 0;
    std::uint64_t blasUploads = 0;
    std::uint64_t blasUploadBytes = 0, blasUploadMicroseconds = 0;
    std::uint64_t instanceUploads = 0;
    std::uint64_t materialUploads = 0;
    std::uint64_t outputAllocations = 0;
    std::uint64_t releasedResources = 0;
    std::uint64_t abandonedResources = 0;
    std::size_t ownedOutputTextures = 0;
};

class IRayTracingBackend
{
public:
    virtual ~IRayTracingBackend() = default;
    virtual bool Init(std::uint64_t contextGeneration,
                      std::string* diagnostic = nullptr) = 0;
    virtual bool RenderEffects(const FRayEffectInputs& inputs,
                               FRayEffectOutputs& outputs,
                               std::string* diagnostic = nullptr) = 0;
    virtual void Shutdown() noexcept = 0;
    virtual const FRayTracingBackendStats& Stats() const = 0;
    virtual const std::vector<std::string>& SceneWarnings() const
    {
        static const std::vector<std::string> none;
        return none;
    }
};

class IRayTracingBackendFactory
{
public:
    virtual ~IRayTracingBackendFactory() = default;
    virtual std::unique_ptr<IRayTracingBackend> Create(
        ERayBackendKind backend, std::string* diagnostic = nullptr) = 0;
};

class IRayEffectsWarningSink
{
public:
    virtual ~IRayEffectsWarningSink() = default;
    virtual void Warn(const std::string& warning) = 0;
};

struct FRayEffectsSchedulerStats : FRaySceneCacheStats
{
    std::uint64_t releasedResources = 0;
    std::uint64_t sceneUploadAttempts = 0;
    std::uint64_t blasUploadAttempts = 0;
    std::uint64_t instanceUploadAttempts = 0;
    std::uint64_t materialUploadAttempts = 0;
    std::uint64_t outputAllocationAttempts = 0;
    std::uint64_t bufferUploadCalls = 0;
    std::uint64_t textureUploadCalls = 0;
    // Lifetime totals, including retired/failed backends and context changes.
    std::uint64_t factoryCalls = 0;
    std::uint64_t backendInitializations = 0;
    std::uint64_t backendCalls = 0;
    std::uint64_t resourceAllocations = 0;
    std::uint64_t sceneUploads = 0;
    std::uint64_t rayDraws = 0;
    std::uint64_t rayDispatches = 0;
    std::uint64_t memoryBarriers = 0;
    std::uint64_t blasUploads = 0;
    std::uint64_t blasUploadBytes = 0, blasUploadMicroseconds = 0;
    std::uint64_t instanceUploads = 0;
    std::uint64_t materialUploads = 0;
    std::uint64_t outputAllocations = 0;
    std::uint64_t warnings = 0;
};

// Pure orchestration/latching policy. The factory and backend are injected so
// selection behavior is fully testable without creating an OpenGL context.
class FRayEffectsScheduler
{
public:
    FRayEffectsScheduler(IRayTracingBackendFactory& factory,
                         IRayEffectsWarningSink& warnings);
    ~FRayEffectsScheduler();

    bool Execute(const FRayEffectInputs& inputs,
                 const FBackendSelection& selection,
                 FRayEffectOutputs& outputs);
    void Shutdown() noexcept;
    const FRayEffectsSchedulerStats& Stats() const { return stats_; }
    const std::string& BackendReason() const { return backendReason_; }
    bool IsFailureLatched(const FBackendSelection& selection, std::uint64_t contextGeneration) const;
    IRayTracingBackend* ActiveBackend() const { return backend_.get(); }
    ERayBackendKind ActiveKind() const
    {
        return effectsActive_ && backend_ ? activeKind_ : ERayBackendKind::None;
    }

private:
    bool EnsureBackend(ERayBackendKind backend,
                       std::uint64_t contextGeneration,
                       std::string& diagnostic);
    void WarnOnce(const std::string& key, const std::string& message);
    void ResetForContext(std::uint64_t contextGeneration) noexcept;
    void CollectBackendStats() noexcept;

    IRayTracingBackendFactory& factory_;
    IRayEffectsWarningSink& warnings_;
    std::unique_ptr<IRayTracingBackend> backend_;
    ERayBackendKind activeKind_ = ERayBackendKind::None;
    std::uint64_t contextGeneration_ = 0;
    std::string failureKey_;
    std::string warningKeys_;
    bool effectsActive_ = false; // Last execution produced effects, not merely an initialized backend.
    std::string backendReason_;
    std::string failureReason_;
    std::string openGLFallbackReason_;
    FRayTracingBackendStats observedBackendStats_;
    FRayEffectsSchedulerStats stats_;
};

class FStderrRayEffectsWarningSink final : public IRayEffectsWarningSink
{
public:
    void Warn(const std::string& warning) override;
};
