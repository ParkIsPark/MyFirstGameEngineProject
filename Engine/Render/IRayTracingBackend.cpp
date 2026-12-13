#include "IRayTracingBackend.h"

#include <utility>
#include <cstdio>

namespace
{
bool HasRequestedEffects(const FRenderFeatures& features)
{
    return features.rayTracing && (features.rayTracedShadows ||
        features.rayTracedGI || features.rayTracedReflections ||
        features.rayTracedTranslucency);
}

std::string RequestKey(const FBackendSelection& selection, std::uint64_t generation)
{
    return std::to_string(generation) + ":" + RayBackendName(selection.selected);
}
} // namespace

FRayEffectsScheduler::FRayEffectsScheduler(IRayTracingBackendFactory& factory,
                                           IRayEffectsWarningSink& warnings)
    : factory_(factory), warnings_(warnings)
{
}

FRayEffectsScheduler::~FRayEffectsScheduler()
{
    Shutdown();
}

bool FRayEffectsScheduler::IsFailureLatched(const FBackendSelection& selection, std::uint64_t contextGeneration) const
{
    return contextGeneration == contextGeneration_ && !failureKey_.empty() &&
           failureKey_ == RequestKey(selection, contextGeneration);
}

void FRayEffectsScheduler::WarnOnce(const std::string& key,
                                    const std::string& message)
{
    backendReason_ = message;
    const std::string token = "\n" + key + "\n";
    if (warningKeys_.find(token) != std::string::npos) return;
    warningKeys_ += token;
    warnings_.Warn(message);
    ++stats_.warnings;
}

void FRayEffectsScheduler::ResetForContext(
    std::uint64_t contextGeneration) noexcept
{
    if (backend_) { backend_->Shutdown(); CollectBackendStats(); }
    backend_.reset();
    activeKind_ = ERayBackendKind::None;
    contextGeneration_ = contextGeneration;
    failureKey_.clear();
    warningKeys_.clear();
    observedBackendStats_ = {};
    backendReason_.clear();
    failureReason_.clear();
    openGLFallbackReason_.clear();
}

void FRayEffectsScheduler::CollectBackendStats() noexcept
{
    if (!backend_) return;
    const auto& current = backend_->Stats();
    // Backends keep lifetime totals while alive; snapshot deltas before any
    // replacement so totals cannot decrease when a new backend starts at zero.
#define ACCUMULATE(field) stats_.field += current.field - observedBackendStats_.field
    ACCUMULATE(resourceAllocations);
    ACCUMULATE(releasedResources);
    ACCUMULATE(sceneUploadAttempts);
    ACCUMULATE(blasUploadAttempts);
    ACCUMULATE(instanceUploadAttempts);
    ACCUMULATE(materialUploadAttempts);
    ACCUMULATE(outputAllocationAttempts);
    ACCUMULATE(bufferUploadCalls);
    ACCUMULATE(textureUploadCalls);
    ACCUMULATE(sceneUploads);
    ACCUMULATE(rayDraws);
    ACCUMULATE(rayDispatches);
    ACCUMULATE(memoryBarriers);
    ACCUMULATE(blasUploads);
    ACCUMULATE(instanceUploads);
    ACCUMULATE(materialUploads);
    ACCUMULATE(outputAllocations);
    ACCUMULATE(blasBuilds);
    ACCUMULATE(blasRebuilds);
    ACCUMULATE(blasReleases);
    ACCUMULATE(blasReuses);
    ACCUMULATE(tlasBuilds);
    ACCUMULATE(displacementBakes);
    ACCUMULATE(displacementBakePreviews);
    ACCUMULATE(displacementBakeReductions);
    ACCUMULATE(blasBuildMicroseconds);
    ACCUMULATE(displacementBakeMicroseconds);
    ACCUMULATE(tlasBuildMicroseconds);
    ACCUMULATE(blasUploadBytes);
    ACCUMULATE(blasUploadMicroseconds);
    stats_.residentBakedTriangles = current.residentBakedTriangles;
    stats_.residentBLASTriangles = current.residentBLASTriangles;
    stats_.residentBLASNodes = current.residentBLASNodes;
    stats_.residentBLASBytes = current.residentBLASBytes;
    stats_.maximumBLASDepth = current.maximumBLASDepth;
    stats_.tlasDepth = current.tlasDepth;
    stats_.residentBLAS = current.residentBLAS;
#undef ACCUMULATE
    observedBackendStats_ = current;
}

bool FRayEffectsScheduler::EnsureBackend(ERayBackendKind kind,
                                         std::uint64_t contextGeneration,
                                         std::string& diagnostic)
{
    if (backend_ && activeKind_ == kind) return true;
    if (backend_) { backend_->Shutdown(); CollectBackendStats(); }
    backend_.reset();
    activeKind_ = kind;
    observedBackendStats_ = {};
    ++stats_.factoryCalls;
    backend_ = factory_.Create(kind, &diagnostic);
    if (!backend_) return false;
    ++stats_.backendInitializations;
    const bool initialized = backend_->Init(contextGeneration, &diagnostic);
    CollectBackendStats();
    if (!initialized)
    {
        backend_->Shutdown();
        CollectBackendStats();
        backend_.reset();
        return false;
    }
    return true;
}

bool FRayEffectsScheduler::Execute(const FRayEffectInputs& inputs,
                                   const FBackendSelection& selection,
                                   FRayEffectOutputs& outputs)
{
    outputs = {};
    effectsActive_ = false;
    if (!HasRequestedEffects(inputs.features))
    {
        backendReason_ = inputs.features.rayTracing
            ? "No secondary ray effects requested" : "Ray tracing master is off";
        return true;
    }
    if (inputs.contextGeneration != contextGeneration_)
        ResetForContext(inputs.contextGeneration);

    const std::string requestKey = RequestKey(selection, inputs.contextGeneration);
    if (failureKey_ == requestKey)
    {
        backendReason_ = failureReason_;
        return true;
    }

    if (!selection.IsAvailable())
    {
        failureKey_ = requestKey;
        WarnOnce(requestKey + ":unavailable",
            selection.fallbackReason.empty()
                ? std::string("Ray effects disabled because the RHI backend is unavailable")
                : selection.fallbackReason);
        failureReason_ = backendReason_;
        return true;
    }

    const bool canFallBack = selection.selected == ERayBackendKind::OpenGLCompute;
    ERayBackendKind selected = selection.selected;
    if (canFallBack && !openGLFallbackReason_.empty())
        selected = ERayBackendKind::OpenGLCompatible;
    std::string diagnostic;
    bool initialized = EnsureBackend(selected, inputs.contextGeneration, diagnostic);
    if (!initialized && selected == ERayBackendKind::OpenGLCompute)
    {
        openGLFallbackReason_ = "OpenGL 4.3 initialization failed: " + diagnostic;
        WarnOnce(requestKey + ":fallback", openGLFallbackReason_ + "; trying OpenGL 3.3");
        selected = ERayBackendKind::OpenGLCompatible;
        diagnostic.clear();
        initialized = EnsureBackend(selected, inputs.contextGeneration, diagnostic);
    }
    if (!initialized)
    {
        failureKey_ = requestKey;
        WarnOnce(requestKey + ":init-failed", std::string("Ray-effects backend ") +
            RayBackendName(selected) + " failed to initialize: " + diagnostic);
        failureReason_ = backendReason_;
        return true;
    }

    ++stats_.backendCalls;
    const bool rendered = backend_->RenderEffects(inputs, outputs, &diagnostic);
    CollectBackendStats();
    if (!rendered)
    {
        outputs = {};
        // Per-frame uploads and draws are transactional. Their failures are
        // recoverable, so keep the initialized backend and retry next frame.
        WarnOnce(requestKey + ":render-failed:" + diagnostic,
            std::string("Ray-effects backend ") + RayBackendName(selected) +
            " failed; retaining raster output: " + diagnostic);
        return true;
    }
    for (const std::string& warning : backend_->SceneWarnings())
        WarnOnce("scene:" + warning, warning);
    effectsActive_ = true;
    backendReason_ = std::string("Selected ") + RayBackendName(selected);
    const auto& fallbackReason = canFallBack ? openGLFallbackReason_ : selection.fallbackReason;
    if (!fallbackReason.empty()) backendReason_ += "; " + fallbackReason;
    return true;
}

void FRayEffectsScheduler::Shutdown() noexcept
{
    effectsActive_ = false;
    if (backend_) { backend_->Shutdown(); CollectBackendStats(); }
    backend_.reset();
    activeKind_ = ERayBackendKind::None;
    contextGeneration_ = 0;
    failureKey_.clear();
    warningKeys_.clear();
    observedBackendStats_ = {};
    backendReason_.clear();
    failureReason_.clear();
    openGLFallbackReason_.clear();
}

void FStderrRayEffectsWarningSink::Warn(const std::string& warning)
{
    std::fprintf(stderr, "[Renderer] warning: %s\n", warning.c_str());
}
