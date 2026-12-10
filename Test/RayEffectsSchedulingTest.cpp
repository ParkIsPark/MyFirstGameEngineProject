// Current complete recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name RayEffectsSchedulingTest
// Prerequisite: Engine.sln Debug|Win32. Older direct compile examples follow.
// & 'C:\msys64\ucrt64\bin\g++.exe' -std=c++17 -Wall -Wextra -pedantic -I./include -I./Engine/Render -I./Engine/RHI -I./Engine/Core -I./Engine/Mesh Test/RayEffectsSchedulingTest.cpp Engine/Render/FGraphicsCapabilities.cpp Engine/Render/IRayTracingBackend.cpp -o RayEffectsSchedulingTest.exe; if ($LASTEXITCODE -eq 0) { .\RayEffectsSchedulingTest.exe }
#include "IRayTracingBackend.h"
#include "FSceneRenderer.h"

#include <cassert>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace
{
class FFakeBackend final : public IRayTracingBackend
{
public:
    bool initResult = true;
    bool renderResult = true;
    int* renderFailuresRemaining = nullptr;
    int* initCalls = nullptr;
    int* renderCalls = nullptr;
    FRenderFeatures* observed = nullptr;
    const std::vector<std::string>* sceneWarnings = nullptr;

    bool Init(std::uint64_t, std::string* diagnostic) override
    {
        ++*initCalls;
        if (!initResult && diagnostic) *diagnostic = "injected initialization failure";
        return initResult;
    }
    bool RenderEffects(const FRayEffectInputs& inputs, FRayEffectOutputs& outputs,
                       std::string* diagnostic) override
    {
        ++*renderCalls;
        *observed = inputs.features;
        if ((renderFailuresRemaining && *renderFailuresRemaining > 0) || !renderResult)
        {
            if (renderFailuresRemaining && *renderFailuresRemaining > 0)
                --*renderFailuresRemaining;
            if (diagnostic) *diagnostic = "injected render failure";
            return false;
        }
        if (inputs.features.rayTracedShadows)
            outputs.shadowedDirectTarget = FRenderOutputView{1, 64, 64, true};
        if (inputs.features.rayTracedGI)
            outputs.globalIlluminationTarget = FRenderOutputView{2, 64, 64, true};
        if (inputs.features.rayTracedReflections || inputs.features.rayTracedTranslucency)
            outputs.opticalContributionTarget = FRenderOutputView{3, 64, 64, true};
        return true;
    }
    void Shutdown() noexcept override {}
    const FRayTracingBackendStats& Stats() const override { return stats; }
    const std::vector<std::string>& SceneWarnings() const override
    { return *sceneWarnings; }

private:
    FRayTracingBackendStats stats;
};

class FFakeFactory final : public IRayTracingBackendFactory
{
public:
    int calls = 0;
    int compatibleCreates = 0;
    int computeCreates = 0;
    int vulkanCreates = 0;
    int initCalls = 0;
    int renderCalls = 0;
    bool computeAvailable = false;
    bool initResult = true;
    bool renderResult = true;
    int renderFailuresRemaining = 0;
    FRenderFeatures observed;
    std::vector<std::string> sceneWarnings;

    std::unique_ptr<IRayTracingBackend> Create(ERayBackendKind backend,
                                               std::string* diagnostic) override
    {
        ++calls;
        if (backend == ERayBackendKind::OpenGLCompute)
        {
            ++computeCreates;
            if (!computeAvailable)
            {
                if (diagnostic) *diagnostic = "Compute backend is not implemented";
                return {};
            }
        }
        else if (backend == ERayBackendKind::Vulkan)
        {
            ++vulkanCreates;
            if (diagnostic) *diagnostic = "injected Vulkan initialization failure";
            return {};
        }
        else ++compatibleCreates;
        auto result = std::make_unique<FFakeBackend>();
        result->initResult = initResult;
        result->renderResult = renderResult;
        result->renderFailuresRemaining = &renderFailuresRemaining;
        result->initCalls = &initCalls;
        result->renderCalls = &renderCalls;
        result->observed = &observed;
        result->sceneWarnings = &sceneWarnings;
        return result;
    }
};

class FWarnings final : public IRayEffectsWarningSink
{
public:
    void Warn(const std::string& warning) override { messages.push_back(warning); }
    std::vector<std::string> messages;
};

FRayEffectInputs Inputs(const FRenderFeatures& features)
{
    FRayEffectInputs result;
    result.features = features;
    result.contextGeneration = 7;
    result.width = 64;
    result.height = 64;
    return result;
}

void SeedNonNeutralOutputs(FRayEffectOutputs& outputs)
{
    outputs.shadowedDirectTarget = FRenderOutputView{91, 64, 64, true};
    outputs.globalIlluminationTarget = FRenderOutputView{92, 64, 64, true};
    outputs.opticalContributionTarget = FRenderOutputView{93, 64, 64, true};
}

void AssertNeutralOutputs(const FRayEffectOutputs& outputs)
{
    assert(!outputs.shadowedDirectTarget);
    assert(!outputs.globalIlluminationTarget);
    assert(!outputs.opticalContributionTarget);
}

void CheckStatus(const FRayEffectsScheduler& scheduler, const FRenderFeatures& features,
                 const char* effective, const char* reason)
{
    FWorldRendererStats stats;
    stats.activeRayBackend = scheduler.ActiveKind();
    stats.backendReason = scheduler.BackendReason();
    assert(DescribeRayTracingStatus(features, stats).find(effective) != std::string::npos);
    assert(stats.backendReason.find(reason) != std::string::npos);
}

void CheckNoWorkCombinations()
{
    FFakeFactory factory;
    FWarnings warnings;
    FRayEffectsScheduler scheduler(factory, warnings);
    FRenderFeatures features;
    FRayEffectOutputs outputs;

    features.rayTracing = false;
    features.rayTracedShadows = features.rayTracedGI =
        features.rayTracedReflections = true;
    features.rayTracedTranslucency = true;
    SeedNonNeutralOutputs(outputs);
    assert(scheduler.Execute(Inputs(features),
        FBackendSelection{ERayBackendKind::OpenGLCompatible, {}}, outputs));

    features.rayTracing = true;
    features.rayTracedShadows = features.rayTracedGI =
        features.rayTracedReflections = false;
    features.rayTracedTranslucency = false;
    assert(scheduler.Execute(Inputs(features),
        FBackendSelection{ERayBackendKind::OpenGLCompatible, {}}, outputs));

    assert(factory.calls == 0);
    assert(factory.initCalls == 0);
    assert(factory.renderCalls == 0);
    assert(scheduler.Stats().resourceAllocations == 0);
    assert(scheduler.Stats().sceneUploads == 0);
    AssertNeutralOutputs(outputs);
}

void CheckExactChildMasksUseOneCall()
{
    const bool masks[][4] = {
        {true, false, false, false}, {false, true, false, false},
        {false, false, true, false}, {false, false, false, true},
        {true, true, true, true},
    };
    for (const auto& mask : masks)
    {
        FFakeFactory factory;
        FWarnings warnings;
        FRayEffectsScheduler scheduler(factory, warnings);
        FRenderFeatures features;
        features.rayTracing = true;
        features.rayTracedShadows = mask[0];
        features.rayTracedGI = mask[1];
        features.rayTracedReflections = mask[2];
        features.rayTracedTranslucency = mask[3];
        FRayEffectOutputs outputs;
        assert(scheduler.Execute(Inputs(features),
            FBackendSelection{ERayBackendKind::OpenGLCompatible, {}}, outputs));
        assert(factory.calls == 1);
        assert(factory.initCalls == 1);
        assert(factory.renderCalls == 1);
        assert(factory.observed.rayTracedShadows == mask[0]);
        assert(factory.observed.rayTracedGI == mask[1]);
        assert(factory.observed.rayTracedReflections == mask[2]);
        assert(factory.observed.rayTracedTranslucency == mask[3]);
        assert(outputs.shadowedDirectTarget.has_value() == mask[0]);
        assert(outputs.globalIlluminationTarget.has_value() == mask[1]);
        assert(outputs.opticalContributionTarget.has_value() == (mask[2] || mask[3]));
    }
}

void CheckOpenGLFallbackAndVulkanFailure()
{
    FRenderFeatures features;
    features.rayTracing = true;
    features.rayTracedShadows = true;
    features.rayTracedGI = features.rayTracedReflections = false;

    {
        FFakeFactory factory;
        FWarnings warnings;
        FRayEffectsScheduler scheduler(factory, warnings);
        FRayEffectOutputs outputs;
        const FBackendSelection automatic = FBackendSelection{ERayBackendKind::OpenGLCompute, {}};
        assert(scheduler.Execute(Inputs(features), automatic, outputs));
        assert(factory.computeCreates == 1);
        assert(factory.compatibleCreates == 1);
        assert(factory.renderCalls == 1);
        assert(warnings.messages.size() == 1);
        CheckStatus(scheduler, features, "On (OpenGL 3.3)", "OpenGL 4.3 initialization failed");
        assert(scheduler.Execute(Inputs(features), automatic, outputs));
        assert(factory.computeCreates == 1);
        assert(factory.compatibleCreates == 1);
        assert(factory.renderCalls == 2);
        assert(warnings.messages.size() == 1);
        CheckStatus(scheduler, features, "On (OpenGL 3.3)", "OpenGL 4.3 initialization failed");
    }

    {
        FFakeFactory factory;
        FWarnings warnings;
        FRayEffectsScheduler scheduler(factory, warnings);
        FRayEffectOutputs outputs;
        const FBackendSelection vulkan{ERayBackendKind::Vulkan, {}};
        SeedNonNeutralOutputs(outputs);
        assert(scheduler.Execute(Inputs(features), vulkan, outputs));
        AssertNeutralOutputs(outputs);
        assert(factory.vulkanCreates == 1 && factory.computeCreates == 0);
        assert(factory.compatibleCreates == 0);
        assert(factory.renderCalls == 0);
        assert(warnings.messages.size() == 1);
        SeedNonNeutralOutputs(outputs);
        assert(scheduler.Execute(Inputs(features), vulkan, outputs));
        AssertNeutralOutputs(outputs);
        assert(factory.vulkanCreates == 1 && factory.computeCreates == 0);
        assert(warnings.messages.size() == 1);
        CheckStatus(scheduler, features, "Disabled", "Vulkan failed to initialize");
    }
}

void CheckOpenGLCapabilityFallbackKeepsItsReason()
{
    FFakeFactory factory;
    FWarnings warnings;
    FRayEffectsScheduler scheduler(factory, warnings);
    FRenderFeatures features;
    features.rayTracing = true;
    const FGraphicsCapabilities missingEntryPoints{4, 3, true, true, false};
    const auto selection = SelectRayBackend(ERHIBackend::OpenGL, missingEntryPoints);
    assert(selection.selected == ERayBackendKind::OpenGLCompatible);
    FRayEffectOutputs outputs;
    assert(scheduler.Execute(Inputs(features), selection, outputs));
    CheckStatus(scheduler, features, "On (OpenGL 3.3)", "required compute entry points are unavailable");
    assert(factory.compatibleCreates == 1 && factory.computeCreates == 0 && warnings.messages.empty());
}

void CheckPermanentInitFailureIsNeutralWarnedAndLatched()
{
    FFakeFactory factory;
    factory.initResult = false;
    FWarnings warnings;
    FRayEffectsScheduler scheduler(factory, warnings);
    FRenderFeatures features;
    features.rayTracing = true;
    features.rayTracedShadows = true;
    features.rayTracedGI = features.rayTracedReflections = false;
    FRayEffectOutputs outputs;
    const FBackendSelection selection = FBackendSelection{ERayBackendKind::OpenGLCompatible, {}};

    assert(!scheduler.IsFailureLatched(selection, 7));
    SeedNonNeutralOutputs(outputs);
    assert(scheduler.Execute(Inputs(features), selection, outputs));
    AssertNeutralOutputs(outputs);
    assert(factory.initCalls == 1 && factory.renderCalls == 0);
    assert(scheduler.IsFailureLatched(selection, 7));
    assert(!scheduler.IsFailureLatched(selection, 8));
    auto changedSelection=selection; changedSelection.selected=ERayBackendKind::OpenGLCompute;
    assert(!scheduler.IsFailureLatched(changedSelection, 7));
    assert(warnings.messages.size() == 1);
    CheckStatus(scheduler, features, "Disabled", "injected initialization failure");
    SeedNonNeutralOutputs(outputs);
    assert(scheduler.Execute(Inputs(features), selection, outputs));
    AssertNeutralOutputs(outputs);
    assert(factory.initCalls == 1 && factory.renderCalls == 0);
    assert(warnings.messages.size() == 1);
    CheckStatus(scheduler, features, "Disabled", "injected initialization failure");

    FRayEffectInputs nextContext = Inputs(features);
    nextContext.contextGeneration = 8;
    factory.initResult = true;
    assert(scheduler.Execute(nextContext, selection, outputs));
    assert(factory.initCalls == 2 && factory.renderCalls == 1);
    assert(!scheduler.IsFailureLatched(selection, 8));
}

void CheckAvailabilityChangeInvalidatesPermanentFailureLatch()
{
    FFakeFactory factory;
    FWarnings warnings;
    FRayEffectsScheduler scheduler(factory, warnings);
    FRenderFeatures features;
    features.rayTracing = true;
    features.rayTracedShadows = true;
    FRayEffectOutputs outputs;

    FBackendSelection unavailable = FBackendSelection{};
    unavailable.fallbackReason = "injected capability unavailable";
    SeedNonNeutralOutputs(outputs);
    assert(scheduler.Execute(Inputs(features), unavailable, outputs));
    AssertNeutralOutputs(outputs);
    assert(factory.calls == 0 && factory.renderCalls == 0);
    CheckStatus(scheduler, features, "Disabled", "injected capability unavailable");
    SeedNonNeutralOutputs(outputs);
    assert(scheduler.Execute(Inputs(features), unavailable, outputs));
    AssertNeutralOutputs(outputs);
    CheckStatus(scheduler, features, "Disabled", "injected capability unavailable");

    const FBackendSelection available = FBackendSelection{ERayBackendKind::OpenGLCompatible, {}};
    assert(scheduler.Execute(Inputs(features), available, outputs));
    assert(factory.calls == 1 && factory.initCalls == 1 && factory.renderCalls == 1);
    assert(outputs.shadowedDirectTarget);
}

void CheckTransientRenderFailureRetriesNextFrame()
{
    FFakeFactory factory;
    factory.renderFailuresRemaining = 2;
    FWarnings warnings;
    FRayEffectsScheduler scheduler(factory, warnings);
    FRenderFeatures features;
    features.rayTracing = true;
    features.rayTracedShadows = true;
    FRayEffectOutputs outputs;
    const FBackendSelection selection = FBackendSelection{ERayBackendKind::OpenGLCompatible, {}};

    SeedNonNeutralOutputs(outputs);
    assert(scheduler.Execute(Inputs(features), selection, outputs));
    AssertNeutralOutputs(outputs);
    assert(factory.renderCalls == 1 && warnings.messages.size() == 1);
    assert(scheduler.ActiveKind() == ERayBackendKind::None);
    const auto failureReason = scheduler.BackendReason();
    assert(failureReason.find("retaining raster") != std::string::npos);
    FWorldRendererStats display;
    display.activeRayBackend = scheduler.ActiveKind(); display.backendReason = failureReason;
    assert(DescribeRayTracingStatus(features, display).find("Disabled") != std::string::npos);
    assert(scheduler.Execute(Inputs(features), selection, outputs));
    assert(factory.renderCalls == 2);
    assert(scheduler.BackendReason() == failureReason && warnings.messages.size() == 1);
    CheckStatus(scheduler, features, "Disabled", "retaining raster");
    assert(scheduler.Execute(Inputs(features), selection, outputs));
    assert(factory.renderCalls == 3);
    display.activeRayBackend = scheduler.ActiveKind();
    assert(DescribeRayTracingStatus(features, display).find("On (OpenGL 3.3)") != std::string::npos);
    assert(outputs.shadowedDirectTarget);
    assert(warnings.messages.size() == 1);
}

void CheckSceneWarningsAreForwardedOnce()
{
    FFakeFactory factory;
    factory.sceneWarnings = {"open translucent mesh uses reflection fallback"};
    FWarnings warnings;
    FRayEffectsScheduler scheduler(factory, warnings);
    FRenderFeatures features;
    features.rayTracing = true;
    features.rayTracedShadows = false;
    features.rayTracedGI = false;
    features.rayTracedReflections = false;
    features.rayTracedTranslucency = true;
    FRayEffectOutputs outputs;
    const FBackendSelection selection = FBackendSelection{ERayBackendKind::OpenGLCompatible, {}};
    assert(scheduler.Execute(Inputs(features), selection, outputs));
    assert(scheduler.Execute(Inputs(features), selection, outputs));
    assert(warnings.messages.size() == 1u);
    assert(warnings.messages.front() == factory.sceneWarnings.front());
}
} // namespace

int main()
{
    CheckNoWorkCombinations();
    CheckExactChildMasksUseOneCall();
    CheckOpenGLFallbackAndVulkanFailure();
    CheckOpenGLCapabilityFallbackKeepsItsReason();
    CheckPermanentInitFailureIsNeutralWarnedAndLatched();
    CheckAvailabilityChangeInvalidatesPermanentFailureLatch();
    CheckTransientRenderFailureRetriesNextFrame();
    CheckSceneWarningsAreForwardedOnce();
    std::cout << "RayEffectsSchedulingTest passed\n";
    return 0;
}
