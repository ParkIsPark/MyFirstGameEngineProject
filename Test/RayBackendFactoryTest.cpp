// Current complete recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name RayBackendFactoryTest
// Prerequisite: Engine.sln Debug|Win32. Older direct compile examples follow.
// & 'C:\msys64\ucrt64\bin\g++.exe' -std=c++17 -Wall -Wextra -pedantic -I./include -I./Engine/Render -I./Engine/Render/OpenGL -I./Engine/RHI -I./Engine/RayTracing Test/RayBackendFactoryTest.cpp Engine/Render/FGraphicsCapabilities.cpp Engine/Render/IRayTracingBackend.cpp Engine/Render/OpenGL/FGL43ComputeApi.cpp -o RayBackendFactoryTest.exe; if ($LASTEXITCODE -eq 0) { .\RayBackendFactoryTest.exe }
#include "FGL43ComputeApi.h"
#include "FGraphicsCapabilities.h"
#include "IRayTracingBackend.h"
#include "UGL33RayTracingBackend.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
class FCompatibleBackend final : public IRayTracingBackend
{
public:
    bool Init(std::uint64_t, std::string*) override { return true; }
    bool RenderEffects(const FRayEffectInputs&, FRayEffectOutputs&,
                       std::string*) override { return true; }
    void Shutdown() noexcept override {}
    const FRayTracingBackendStats& Stats() const override { return stats_; }
private:
    FRayTracingBackendStats stats_;
};

class FComputeBackend final : public IRayTracingBackend
{
public:
    bool Init(std::uint64_t, std::string*) override { return true; }
    bool RenderEffects(const FRayEffectInputs&, FRayEffectOutputs&,
                       std::string*) override { return true; }
    void Shutdown() noexcept override {}
    const FRayTracingBackendStats& Stats() const override { return stats_; }
private:
    FRayTracingBackendStats stats_;
};

void CheckProductionFactoryRoutesDistinctRegisteredBackends()
{
    FOpenGLRayTracingBackendFactory factory(
        [] { return std::make_unique<FCompatibleBackend>(); },
        [] { return std::make_unique<FComputeBackend>(); });
    std::string diagnostic;
    std::unique_ptr<IRayTracingBackend> compatible = factory.Create(
        ERayBackendKind::OpenGLCompatible, &diagnostic);
    assert(compatible);
    assert(dynamic_cast<FCompatibleBackend*>(compatible.get()));

    std::unique_ptr<IRayTracingBackend> compute = factory.Create(
        ERayBackendKind::OpenGLCompute, &diagnostic);
    assert(compute);
    assert(dynamic_cast<FComputeBackend*>(compute.get()));
    assert(typeid(*compatible) != typeid(*compute));
}

class FFakeProcSource final : public IGL43ProcAddressSource
{
public:
    FGL43GenericProc Resolve(const char* name) const override
    {
        const auto found = entries.find(name);
        return found == entries.end() ? nullptr : found->second;
    }
    std::unordered_map<std::string, FGL43GenericProc> entries;
};

void StubProc() {}

void CheckLoaderNamesMissingEntryPoint()
{
    FFakeProcSource source;
    for (const char* name : FGL43ComputeApi::RequiredEntryPointNames())
        source.entries.emplace(name, &StubProc);
    source.entries.erase("glDispatchCompute");

    FGL43ComputeApi api;
    std::string diagnostic;
    assert(!api.Load(source, &diagnostic));
    assert(diagnostic.find("glDispatchCompute") != std::string::npos);
    assert(!api.IsLoaded());

    source.entries.clear();
    for (const char* name : FGL43ComputeApi::RequiredEntryPointNames())
        source.entries.emplace(name, &StubProc);
    source.entries.erase("glGetInteger64v");
    diagnostic.clear();
    assert(!api.Load(source, &diagnostic));
    assert(diagnostic.find("glGetInteger64v") != std::string::npos);
    assert(!api.IsLoaded());
}

class FFakeBackend final : public IRayTracingBackend
{
public:
    FFakeBackend(bool init, int& initCalls, int& renderCalls)
        : init_(init), initCalls_(initCalls), renderCalls_(renderCalls) {}
    bool Init(std::uint64_t, std::string* diagnostic) override
    {
        ++initCalls_;
        if (!init_ && diagnostic) *diagnostic = "injected compute init failure";
        return init_;
    }
    bool RenderEffects(const FRayEffectInputs& inputs, FRayEffectOutputs& outputs,
                       std::string*) override
    {
        ++renderCalls_;
        if (inputs.features.rayTracedShadows)
            outputs.shadowedDirectTarget = FRenderOutputView{1, 64, 64, true};
        return true;
    }
    void Shutdown() noexcept override {}
    const FRayTracingBackendStats& Stats() const override { return stats_; }
private:
    bool init_;
    int& initCalls_;
    int& renderCalls_;
    FRayTracingBackendStats stats_;
};

class FFakeFactory final : public IRayTracingBackendFactory
{
public:
    explicit FFakeFactory(bool computeInit = false) : computeInit_(computeInit) {}

    std::unique_ptr<IRayTracingBackend> Create(
        ERayBackendKind backend, std::string*) override
    {
        if (backend == ERayBackendKind::OpenGLCompute)
        {
            ++computeCreates;
            return std::make_unique<FFakeBackend>(computeInit_, computeInits,
                                                  computeRenders);
        }
        ++compatibleCreates;
        return std::make_unique<FFakeBackend>(true, compatibleInits,
                                              compatibleRenders);
    }
    int computeCreates = 0, compatibleCreates = 0;
    int computeInits = 0, compatibleInits = 0;
    int computeRenders = 0, compatibleRenders = 0;
private:
    bool computeInit_ = false;
};

class FWarnings final : public IRayEffectsWarningSink
{
public:
    void Warn(const std::string& value) override { messages.push_back(value); }
    std::vector<std::string> messages;
};

FRayEffectInputs Inputs(bool master, bool shadows)
{
    FRayEffectInputs inputs;
    inputs.contextGeneration = 41;
    inputs.width = inputs.height = 8;
    inputs.features.rayTracing = master;
    inputs.features.rayTracedShadows = shadows;
    inputs.features.rayTracedGI = false;
    inputs.features.rayTracedReflections = false;
    inputs.features.rayTracedTranslucency = false;
    return inputs;
}

void CheckSchedulerFallbackAndLazyWork()
{
    {
        FFakeFactory factory;
        FWarnings warnings;
        FRayEffectsScheduler scheduler(factory, warnings);
        FRayEffectOutputs outputs;
        assert(scheduler.Execute(Inputs(false, true),
                                 FBackendSelection{ERayBackendKind::OpenGLCompute, {}}, outputs));
        assert(scheduler.Execute(Inputs(true, false),
                                 FBackendSelection{ERayBackendKind::OpenGLCompute, {}}, outputs));
        assert(factory.computeCreates == 0 && factory.compatibleCreates == 0);
    }

    {
        FFakeFactory factory(true);
        FWarnings warnings;
        FRayEffectsScheduler scheduler(factory, warnings);
        FRayEffectOutputs outputs;
        const FBackendSelection compatible{ERayBackendKind::OpenGLCompatible, {}};
        assert(scheduler.Execute(Inputs(true, true), compatible, outputs));
        assert(factory.compatibleCreates == 1 && factory.compatibleRenders == 1);
        assert(scheduler.ActiveKind() == ERayBackendKind::OpenGLCompatible);

        const FBackendSelection automatic{ERayBackendKind::OpenGLCompute, {}};
        assert(scheduler.Execute(Inputs(true, true), automatic, outputs));
        assert(factory.computeCreates == 1 && factory.computeInits == 1);
        assert(factory.computeRenders == 1);
        assert(factory.compatibleRenders == 1);
        assert(scheduler.ActiveKind() == ERayBackendKind::OpenGLCompute);
        assert(warnings.messages.empty());
    }

    {
        FFakeFactory factory;
        FWarnings warnings;
        FRayEffectsScheduler scheduler(factory, warnings);
        FRayEffectOutputs outputs;
        const FBackendSelection automatic{ERayBackendKind::OpenGLCompute, {}};
        assert(scheduler.Execute(Inputs(true, true), automatic, outputs));
        assert(scheduler.Execute(Inputs(true, true), automatic, outputs));
        assert(factory.computeCreates == 1 && factory.computeInits == 1);
        assert(factory.compatibleCreates == 1 && factory.compatibleInits == 1);
        assert(factory.compatibleRenders == 2);
        assert(scheduler.ActiveKind() == ERayBackendKind::OpenGLCompatible);
        assert(warnings.messages.size() == 1);
    }

}
} // namespace

int main()
{
    CheckProductionFactoryRoutesDistinctRegisteredBackends();
    CheckSchedulerFallbackAndLazyWork();
    CheckLoaderNamesMissingEntryPoint();
    std::cout << "RayBackendFactoryTest passed\n";
    return 0;
}
