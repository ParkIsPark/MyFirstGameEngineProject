// Current complete recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name RenderPerformanceInvariantTest
// Prerequisite: Engine.sln Debug|Win32. Older direct compile examples follow.
// Build Engine.sln Debug|Win32 first, then from the repository root in PowerShell:
// $includes = (Get-ChildItem Engine -Directory -Recurse).FullName | ForEach-Object { '/I"' + $_ + '"' }
// $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" -arch=x86 >nul && cl /nologo /std:c++17 /EHsc /MDd /DWIN32 /D_DEBUG /Iinclude ' + ($includes -join ' ') + ' Test\RenderPerformanceInvariantTest.cpp /Fe:RenderPerformanceInvariantTest.exe bin\Engine.lib /link /LIBPATH:lib glew32.lib freeglut.lib glfw3dll.lib opengl32.lib glu32.lib assimp-vc143-mt.lib'; & cmd.exe /d /c $cmd
// $env:Path = "$PWD\bin;$env:Path"; .\RenderPerformanceInvariantTest.exe
// Real GL companion (bounded): .\bin\Test.exe --render-performance-selftest
// Breaks caught: per-instance geometry uploads, work with RT master off, and
// loss of cumulative ray allocation/upload totals when switching backends.
#include "AActor.h"
#include "UMeshComponent.h"
#include "UWorld.h"
#include "UGPUMeshCache.h"
#include "FRenderScene.h"
#include "FRenderPipelinePlan.h"
#include "IRayTracingBackend.h"
#include "FShaderType.h"
#include "UMeshRayTracer.h"
#include "Shaders/SharedLightingShaderSource.h"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>

struct FMeshRayTracerTestAccess {
    static void CheckManyMeshes() {
        UMeshRayTracer tracer; constexpr size_t count=2000;
        std::vector<UMeshRayTracer::MeshKey> active; active.reserve(count);
        for(size_t i=1;i<=count;++i) { tracer.blas_.emplace(UMeshRayTracer::MeshKey{i,1},UMeshRayTracer::MeshBlas{}); if(i%2==0) active.emplace_back(i,1); }
        std::size_t visits=0; tracer.PruneBlas(active,&visits);
        if(tracer.blas_.size()!=count/2 || visits>count+active.size()) std::abort();
        for(const auto& key:active) if(!tracer.blas_.count(key)) std::abort();
    }
};

static void Require(bool value, const char* message)
{
    if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}

static std::string ReadSource(const char* path)
{
    std::ifstream input(path, std::ios::binary);
    Require(bool(input), path);
    std::ostringstream text;
    text << input.rdbuf();
    std::string source = text.str();
    source.erase(std::remove(source.begin(), source.end(), '\r'), source.end());
    return source;
}

static std::size_t CountText(const std::string& text, const std::string& needle)
{
    std::size_t count = 0;
    for (std::size_t offset = 0;
         (offset = text.find(needle, offset)) != std::string::npos;
         offset += needle.size())
        ++count;
    return count;
}

static std::string FunctionBody(const std::string& source, const char* marker)
{
    const std::size_t signature = source.find(marker);
    Require(signature != std::string::npos, marker);
    const std::size_t open = source.find('{', signature);
    Require(open != std::string::npos, marker);
    int depth = 0;
    for (std::size_t offset = open; offset < source.size(); ++offset)
    {
        if (source[offset] == '{') ++depth;
        else if (source[offset] == '}' && --depth == 0)
            return source.substr(open, offset - open + 1u);
    }
    Require(false, marker);
    return {};
}

static void CheckFinalRendererSourceInvariants()
{
    const std::string shared = ReadSource(
        "Engine/Render/Shaders/SharedLightingShaderSource.h");
    const std::string hardware = ReadSource(
        "Engine/Render/Shaders/HardwareRasterShaders.h");
    const std::string raster = ReadSource(
        "Engine/Render/Shaders/RasterLightingShaders.h");
    const std::string fragment = ReadSource(
        "Engine/Render/Shaders/RayEffectsFragmentShaders.h");
    const std::string compute = ReadSource(
        "Engine/Render/Shaders/RayEffectsComputeShaders.h");
    const std::string evaluator = SharedLightingShaderSource::PointLightFunctions();
    const std::string generatedHardware =
        SharedLightingShaderSource::BuildHardwareGeometryShader();
    const std::string generatedRaster =
        SharedLightingShaderSource::BuildRasterLightingFragmentShader();
    const std::string generatedFragment =
        SharedLightingShaderSource::BuildRayEffectsFragmentShader();
    const std::string generatedCompute =
        SharedLightingShaderSource::BuildRayEffectsComputeShader();
    Require(generatedHardware == std::string(HardwareRasterShaders::GeometryBeforePointLight) +
            evaluator + HardwareRasterShaders::GeometryAfterPointLight &&
        generatedRaster == std::string(RasterLightingShaders::LightingBeforePointLight) +
            evaluator + SharedLightingShaderSource::PointShadowFunctions() + RasterLightingShaders::LightingAfterPointLight &&
        generatedFragment == std::string(RayEffectsFragmentShaders::EffectsBeforePointLight) +
            evaluator + RayEffectsFragmentShaders::EffectsAfterPointLight &&
        generatedCompute == std::string(RayEffectsComputeShaders::EffectsBeforePointLight) +
            RayEffectsReconstructionShaders::History + evaluator + RayEffectsComputeShaders::EffectsAfterPointLight &&
        CountText(generatedCompute, "bool previousPixel(") == 1 &&
        CountText(generatedHardware, "void evaluatePointLight(") == 1 &&
        CountText(generatedRaster, "void evaluatePointLight(") == 1 &&
        CountText(generatedFragment, "void evaluatePointLight(") == 1 &&
        CountText(generatedCompute, "void evaluatePointLight(") == 1 &&
        CountText(generatedHardware, "lightSource / distanceSquared") == 1 &&
        CountText(generatedRaster, "lightSource / distanceSquared") == 1 &&
        CountText(generatedFragment, "lightSource / distanceSquared") == 1 &&
        CountText(generatedCompute, "lightSource / distanceSquared") == 1 &&
        CountText(shared, "void evaluatePointLight(") == 1 &&
        CountText(shared, "PointLightFunctions()") == 5 &&
        hardware.find("void evaluatePointLight(") == std::string::npos &&
        raster.find("void evaluatePointLight(") == std::string::npos &&
        fragment.find("void evaluatePointLight(") == std::string::npos &&
        compute.find("void evaluatePointLight(") == std::string::npos,
        "all raster/ray shaders consume one shared point-light implementation");

    const std::string presentation = ReadSource(
        "Engine/Render/Shaders/HybridPresentationShaders.h");
    Require(CountText(presentation, "vec3 linearToSRGB(") == 1 &&
        CountText(presentation, "linearToSRGB(mapped)") == 1 &&
        hardware.find("linearToSRGB") == std::string::npos &&
        raster.find("linearToSRGB") == std::string::npos &&
        fragment.find("linearToSRGB") == std::string::npos &&
        compute.find("linearToSRGB") == std::string::npos,
        "presentation owns the single linear-to-sRGB conversion");

    const std::string rasterizerCpp = ReadSource("Engine/Render/UHardwareRasterizer.cpp");
    const std::string lightingCpp = ReadSource("Engine/Render/URasterLightingPass.cpp");
    const std::string presentationCpp = ReadSource("Engine/Render/UHybridPresentationPass.cpp");
    const std::string gl33Cpp = ReadSource("Engine/Render/OpenGL/UGL33RayTracingBackend.cpp");
    const std::string gl43Cpp = ReadSource("Engine/Render/OpenGL/UGL43RayTracingBackend.cpp");
    const std::string rayCommon = ReadSource("Engine/Render/OpenGL/FRayEffectsBackendCommon.h");
    const std::string reconstructionCpp = ReadSource("Engine/Render/URayEffectsReconstruction.cpp");
    const std::string reconstructionState = ReadSource("Engine/Render/OpenGL/FOpenGLReconstructionState.h");
    const std::string renderSources = rasterizerCpp + lightingCpp + presentationCpp +
        gl33Cpp + gl43Cpp + rayCommon + reconstructionCpp + reconstructionState;
    const std::string rhiCommandCpp = ReadSource("Engine/RHI/OpenGL/FOpenGLCommandList.cpp");
    const std::string rhiStateCpp = ReadSource("Engine/RHI/OpenGL/FOpenGLStateScope.cpp");
    const std::string rhiDraw = FunctionBody(rhiCommandCpp, "void FOpenGLCommandList::SetPipeline(");
    const std::string rhiRestore = FunctionBody(rhiStateCpp, "void RestoreState(");
    const std::string presentationDraw = FunctionBody(presentationCpp, "bool UHybridPresentationPass::Present(");
    const auto lightingRender=FunctionBody(lightingCpp, "bool URasterLightingPass::Render(");
    const std::string reflectionDraw = FunctionBody(lightingCpp, "bool URasterLightingPass::RenderReflections(");
    const std::string rhiCommandHeader = ReadSource("Engine/RHI/OpenGL/FOpenGLCommandList.h");
    const std::string gl33Draw = FunctionBody(gl33Cpp,
        "bool UGL33RayTracingBackend::RenderEffects(");
    const std::string reconstructionDraw = FunctionBody(reconstructionCpp,
        "bool URayEffectsReconstruction::Reconstruct(const UHardwareGBuffer& gbuffer,const FRayEffectOutputs& raw,const FTemporalFrame& frame,const FRenderQuality& quality,std::uint64_t generation,FRayEffectOutputs& out,FRHIDevice& device");
    const std::string gl33Restore = FunctionBody(gl33Cpp, "void RestoreState(");
    const std::string reconstructionRestore = FunctionBody(reconstructionState, "~FState()");
    const auto operationalDisablesSRGB = [](const std::string& function) {
        return CountText(function, "glDisable(GL_FRAMEBUFFER_SRGB)") == 1 &&
            function.find("glEnable(GL_FRAMEBUFFER_SRGB)") == std::string::npos;
    };
    const auto restoresSRGBBothWays = [](const std::string& function) {
        return CountText(function, "glEnable(GL_FRAMEBUFFER_SRGB)") == 1 &&
            CountText(function, "glDisable(GL_FRAMEBUFFER_SRGB)") == 1;
    };
    Require(operationalDisablesSRGB(rhiDraw) &&
        rasterizerCpp.find("commands.SetPipeline(*depthPipeline_)") != std::string::npos &&
        rasterizerCpp.find("commands.SetPipeline(*opaquePipeline_)") != std::string::npos &&
        lightingRender.find("commands.SetPipeline(shader.Pipeline())") != std::string::npos &&
        reflectionDraw.find("commands.SetPipeline(shader.Pipeline())") != std::string::npos &&
        presentationDraw.find("commands->SetPipeline(shader.Pipeline())") != std::string::npos &&
        presentationDraw.find("device_->CreateCommandList()") != std::string::npos &&
        rhiCommandHeader.find("FOpenGLStateScope state_") != std::string::npos &&
        operationalDisablesSRGB(gl33Draw) &&
        reconstructionDraw.find("commands.SetPipeline(accumulateShader.Pipeline())") != std::string::npos &&
        reconstructionDraw.find("commands.SetPipeline(filterShader.Pipeline())") != std::string::npos &&
        restoresSRGBBothWays(rhiRestore) &&
        restoresSRGBBothWays(gl33Restore) &&
        restoresSRGBBothWays(reconstructionRestore) &&
        (gl43Cpp + rayCommon).find("glEnable(GL_FRAMEBUFFER_SRGB)") == std::string::npos &&
        (gl43Cpp + rayCommon).find("glDisable(GL_FRAMEBUFFER_SRGB)") == std::string::npos &&
        renderSources.find("glMatrixMode") == std::string::npos &&
        renderSources.find("glOrtho") == std::string::npos &&
        renderSources.find("glBegin(") == std::string::npos &&
        renderSources.find("glDrawPixels") == std::string::npos &&
        renderSources.find("glEnable(GL_LIGHTING)") == std::string::npos,
        "each draw function disables framebuffer sRGB independently of restoration and no fixed-function path returns");

    const std::string shaderTypes = ReadSource("Engine/Render/Shaders/FShaderType.cpp");
    const std::string gl33Program = FunctionBody(gl33Cpp, "bool BuildProgram(");
    const std::string gl43Program = FunctionBody(gl43Cpp, "bool CompileComputeProgram(");
    Require(CountText(shaderTypes, "BuildHardwareGeometryShader()") == 2 &&
        CountText(shaderTypes, "BuildRasterLightingFragmentShader()") == 1 &&
        CountText(gl33Program, "SharedLightingShaderSource::BuildRayEffectsFragmentShader()") == 1 &&
        CountText(gl43Program, "SharedLightingShaderSource::BuildRayEffectsComputeShader()") == 1 &&
        CountText(gl33Cpp, "BuildRayEffectsFragmentShader()") == 1 &&
        CountText(gl43Cpp, "BuildRayEffectsComputeShader()") == 1,
        "each production shader initialization calls its one intended shared-lighting builder");
    Require(lightingRender.find("GetOrCreatePipeline")==std::string::npos && lightingRender.find("UniformLocation")==std::string::npos &&
        reflectionDraw.find("GetOrCreatePipeline")==std::string::npos && reflectionDraw.find("UniformLocation")==std::string::npos &&
        presentationDraw.find("glGetUniformLocation")==std::string::npos,
        "render paths reuse initialized pipelines and uniform bindings");
    EnsureBuiltinShaderTypes();
    const auto& registered=RegisteredGlobalShaders();
    Require(registered.size() == 13 &&
        std::find(registered.begin(),registered.end(),&FWidgetSDFShader::StaticType()) != registered.end() &&
        std::find(registered.begin(),registered.end(),&FPostProcessFXAAShader::StaticType()) != registered.end() &&
        std::find(registered.begin(),registered.end(),&FPostProcessBloomShader::StaticType()) != registered.end() &&
        std::find(registered.begin(),registered.end(),&FPostProcessFilterShader::StaticType()) != registered.end() &&
        std::find(registered.begin(),registered.end(),&FPresentShader::StaticType()) != registered.end() &&
        std::find(registered.begin(),registered.end(),&FPointShadowShader::StaticType()) != registered.end() &&
        std::find(registered.begin(),registered.end(),&FDepthShader::StaticType()) != registered.end() &&
        std::find(registered.begin(),registered.end(),&FBaseShader::StaticType()) != registered.end() &&
        std::find(registered.begin(),registered.end(),&FLightingShader::StaticType()) != registered.end() &&
        std::find(registered.begin(),registered.end(),&FReflectionShader::StaticType()) != registered.end() &&
        std::find(registered.begin(),registered.end(),&FForwardShader::StaticType()) != registered.end() &&
        std::find(registered.begin(),registered.end(),&FForwardBackgroundShader::StaticType()) != registered.end() &&
        std::find(registered.begin(),registered.end(),&FEditorGridShader::StaticType()) != registered.end(),
        "all global shaders register when linked through Engine.lib");

    const std::string outputs = ReadSource("Engine/Render/FRenderOutputs.h");
    const std::string hybrid = ReadSource(
        "Engine/Render/Shaders/HybridPresentationShaders.h");
    Require(outputs.find("shadowVisibilityTarget") == std::string::npos &&
        hybrid.find("shadowVisibilityTarget") == std::string::npos &&
        hybrid.find("raster * visibility") == std::string::npos,
        "shadows cannot regress to a whole-raster visibility multiply");

    const std::string geometry = FunctionBody(shaderTypes, "std::vector<FShaderParameterField> FBaseShader::Fields()");
    Require(hardware.find("layout(location = 10) in uvec2 aIdentities") != std::string::npos &&
        hardware.find("flat uvec2 identities") != std::string::npos &&
        hardware.find("oIdentity = fsIn.identities") != std::string::npos &&
        geometry.find("uObjectIdentity") == std::string::npos &&
        geometry.find("uMaterialIdentity") == std::string::npos &&
        rasterizerCpp.find("commands.DrawIndexedInstanced(") != std::string::npos,
        "instanced identity remains integer and flat through geometry to the G-buffer");
    Require(geometry.find("uEnvironmentTint") == std::string::npos &&
        geometry.find("uSkyHorizon") == std::string::npos &&
        geometry.find("uSkyZenith") == std::string::npos &&
        geometry.find("uSkyExponent") == std::string::npos &&
        geometry.find("uAmbientStrength") == std::string::npos &&
        geometry.find("uHasEnvironmentTexture") == std::string::npos &&
        geometry.find("uEnvironmentTexture") == std::string::npos,
        "deferred geometry does not upload obsolete environment/ambient uniforms");

    const std::string rayCache = ReadSource("Engine/RayTracing/FRaySceneCache.cpp");
    Require(rasterizerCpp.find("material.texData.data()") == std::string::npos &&
        rayCache.find("HashBytes(hash, source.texData.data()") == std::string::npos,
        "steady material signatures never scan texture payload bytes");
    Require(CountText(rasterizerCpp, "ResampleRGBA8ToLayer(") == 2 &&
        CountText(rayCache, "ResampleRGBA8ToLayer(") == 2,
        "raster uploads and ray layers share one 1/2/3/4-channel canonicalizer");
    Require(hardware.find("texture(uDiffuseTexture") ==
            hardware.find("inline constexpr const char* Fragment") +
                hardware.substr(hardware.find("inline constexpr const char* Fragment"))
                    .find("texture(uDiffuseTexture") &&
        hardware.substr(0, hardware.find("inline constexpr const char* Fragment"))
            .find("texture(uDiffuseTexture") == std::string::npos,
        "mip-filtered albedo is sampled only in the fragment stage");
    Require(CountText(fragment, "for(int internalBounce=0;internalBounce<4;") == 1 &&
        CountText(compute, "for(int internalBounce=0;internalBounce<4;") == 1 &&
        CountText(fragment, "reflect(insideDirection,exitNormal)") == 1 &&
        CountText(compute, "reflect(insideDirection,exitNormal)") == 1,
        "exit-boundary TIR continues inside the closed material with a finite budget");

    const std::string gl33 = ReadSource("Engine/Render/OpenGL/UGL33RayTracingBackend.cpp");
    const std::string gl33Header = ReadSource("Engine/Render/OpenGL/UGL33RayTracingBackend.h");
    Require(gl33.find("instanceIdentityTexels") == std::string::npos &&
        gl33.find("instanceIdentityBuffer_") == std::string::npos &&
        gl33.find("instanceIdentityTexture_") == std::string::npos &&
        gl33Header.find("instanceIdentityBuffer_") == std::string::npos &&
        gl33Header.find("instanceIdentityTexture_") == std::string::npos,
        "GL3.3 identity uses packed instance texel 3 without a redundant typed TBO");
}

class UploadAdapter final : public IMeshGPUUploadAdapter
{
public:
    unsigned uploads = 0, reuploads = 0, live = 0;
    std::uint64_t ActiveContextGeneration() const noexcept override { return 1; }
    FGPUMeshResource CreateAndUpload(const FMeshGPUUploadView& view, std::uint64_t generation) override
    {
        Require(view.vertexCount == 24 && view.indexCount == 36, "cube geometry upload is complete");
        ++uploads; ++live;
        FGPUMeshResource result; result.uploadIdentity = uploads; result.contextGeneration = generation; return result;
    }
    bool Reupload(FGPUMeshResource&, const FMeshGPUUploadView&, std::string&) noexcept override { ++reuploads; return true; }
    void Destroy(FGPUMeshResource& resource) noexcept override { --live; resource = {}; }
    void Abandon(FGPUMeshResource& resource) noexcept override { Destroy(resource); }
};

class AllocationBackend final : public IRayTracingBackend
{
public:
    explicit AllocationBackend(bool succeeds = true) : succeeds(succeeds) {}
    bool succeeds;
    FRayTracingBackendStats stats;
    bool Init(std::uint64_t, std::string* diagnostic) override
    { ++stats.resourceAllocations; if (!succeeds && diagnostic) *diagnostic = "deliberate initialization failure"; return succeeds; }
    bool RenderEffects(const FRayEffectInputs&, FRayEffectOutputs&, std::string*) override
    { ++stats.sceneUploads; return true; }
    void Shutdown() noexcept override {}
    const FRayTracingBackendStats& Stats() const override { return stats; }
};
class Factory final : public IRayTracingBackendFactory
{
public:
    ERayBackendKind failingKind = ERayBackendKind::None;
    std::unique_ptr<IRayTracingBackend> Create(ERayBackendKind kind, std::string*) override
    { return std::make_unique<AllocationBackend>(kind != failingKind); }
};
class Warnings final : public IRayEffectsWarningSink
{
public:
    void Warn(const std::string&) override {}
};

int main()
{
    FMeshRayTracerTestAccess::CheckManyMeshes();
    CheckFinalRendererSourceInvariants();
    for (int count : {1, 100, 1000})
    {
        std::unique_ptr<UMesh> cube(UMesh::GenerateCube(glm::vec3(1.0f)));
        UWorld world;
        for (int i = 0; i < count; ++i)
        {
            auto* actor = new AActor(); auto* component = new UMeshComponent();
            component->mesh = cube.get(); actor->SetMesh(component);
            actor->SetActorLocation(glm::vec3(float(i % 32) * 0.05f, float(i / 32) * 0.05f, -5.0f));
            world.Spawn(actor);
        }
        UploadAdapter adapter;
        UGPUMeshCache cache(adapter);
        for (int frame = 0; frame < 4; ++frame)
        {
            if (frame == 2) world.GetScene().Actors.front()->SetActorLocation(glm::vec3(0, 0, -6));
            if (frame == 3) cube->MarkGeometryDirty();
            const auto scene = ExtractRenderScene(world, world.GetCamera());
            Require(scene.meshes.size() == std::size_t(count), "one extracted instance per Actor");
            cache.BeginFrame();
            for (const auto& instance : scene.meshes) cache.Acquire(*instance.mesh, 1);
            cache.ReleaseUnused();
            Require(cache.Stats().uploads == 1 && adapter.uploads == 1, "one geometry upload across all shared instances");
            Require(cache.Stats().reuploads == (frame == 3 ? 1u : 0u) && adapter.reuploads == (frame == 3 ? 1u : 0u), "unchanged/transform/revision upload deltas");
            Require(cache.Stats().residentResources == 1 && adapter.live == 1, "one resident geometry resource");
        }
        cache.Clear(); Require(adapter.live == 0 && cache.Stats().residentResources == 0, "geometry shutdown releases ownership");
        FRenderFeatures off; off.rayTracing = false;
        const auto plan = BuildRenderPipelinePlan(off);
        Require(std::find(plan.begin(), plan.end(), ERenderPass::RayTracedEffects) == plan.end(), "RT-off plan has no ray pass");
    }
    Factory factory; Warnings warnings; FRayEffectsScheduler scheduler(factory, warnings);
    FRayEffectInputs inputs; inputs.contextGeneration = 1;
    FBackendSelection selection{ERayBackendKind::OpenGLCompatible, {}};
    FRayEffectOutputs outputs;
    scheduler.Execute(inputs, selection, outputs);
    Require(scheduler.Stats().factoryCalls == 0 && scheduler.Stats().resourceAllocations == 0 && scheduler.Stats().backendCalls == 0, "RT master off performs no backend work");
    inputs.features.rayTracing = true;
    scheduler.Execute(inputs, selection, outputs);
    Require(scheduler.Stats().resourceAllocations == 1, "first backend allocation is observable");
    selection.selected = ERayBackendKind::OpenGLCompute;
    scheduler.Execute(inputs, selection, outputs);
    Require(scheduler.Stats().resourceAllocations == 2 && scheduler.Stats().sceneUploads == 2, "ray allocation/upload totals remain cumulative across backend replacement");
    scheduler.Shutdown();
    factory.failingKind = ERayBackendKind::Vulkan;
    selection.selected = ERayBackendKind::Vulkan;
    scheduler.Execute(inputs, selection, outputs);
    Require(scheduler.Stats().resourceAllocations == 3 && scheduler.ActiveKind() == ERayBackendKind::None &&
        scheduler.BackendReason().find("deliberate initialization failure") != std::string::npos,
        "failed initialization retains allocation work and meaningful reason");
    inputs.features.rayTracing = false; scheduler.Execute(inputs, selection, outputs);
    inputs.features.rayTracing = true; scheduler.Execute(inputs, selection, outputs);
    Require(scheduler.BackendReason().find("deliberate initialization failure") != std::string::npos,
        "latched failure reason survives RT off/on");
    factory.failingKind = ERayBackendKind::OpenGLCompute;
    selection.selected = ERayBackendKind::OpenGLCompute;
    scheduler.Execute(inputs, selection, outputs);
    Require(scheduler.ActiveKind() == ERayBackendKind::OpenGLCompatible &&
        scheduler.BackendReason().find("OpenGL 4.3 initialization failed") != std::string::npos, "automatic initialization fallback is observable");
    inputs.features.rayTracing = false; scheduler.Execute(inputs, selection, outputs);
    inputs.features.rayTracing = true; scheduler.Execute(inputs, selection, outputs);
    Require(scheduler.BackendReason().find("OpenGL 4.3 initialization failed") != std::string::npos,
        "successful latched fallback reason survives RT off/on");
    std::cout << "RenderPerformanceInvariantTest passed (1/100/1000 shared Actors and scheduler lifetime totals)\n";
}
