// Current complete recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name WorldRendererRoutingTest
// Prerequisite: Engine.sln Debug|Win32. Older direct compile examples follow.
// Build Engine.sln Debug|Win32 first, then from the repository root:
// $includes = (Get-ChildItem Engine -Directory -Recurse).FullName | ForEach-Object { '/I"' + $_ + '"' }
// $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" -arch=x86 >nul && cl /nologo /std:c++17 /EHsc /MDd /DWIN32 /D_DEBUG /Iinclude ' + ($includes -join ' ') + ' Test\WorldRendererRoutingTest.cpp /Fe:WorldRendererRoutingTest.exe bin\Engine.lib /link /LIBPATH:lib glew32.lib freeglut.lib glfw3dll.lib opengl32.lib glu32.lib assimp-vc143-mt.lib'; & cmd.exe /d /c $cmd
// $env:Path = "$PWD\bin;$env:Path"; .\WorldRendererRoutingTest.exe
#include "FRenderOutputs.h"
#include "FRenderMath.h"
#include "FRenderScene.h"
#include "FShaderType.h"
#include "FVulkanDevice.h"
#include "FRenderTarget.h"
#include "FDeprecatedWorldRenderExecutor.h"
#include "FTransform.h"
#include "UGBuffer.h"
#include "URasterizer.h"
#include "FSceneRenderer.h"
#include "FScene.h"
#include "FSceneView.h"

#include "AActor.h"
#include "ACamera.h"
#include "ALight.h"
#include "EnvironmentLightComponent.h"
#include "PointLightComponent.h"
#include "UDirectionalLightComponent.h"
#include "FWorldSerializer.h"
#include "UMesh.h"
#include "UMeshComponent.h"
#include "UWorld.h"

#include <algorithm>
#include <iterator>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{
template <typename T, typename = void>
struct THasWorldMember : std::false_type {};

template <typename T>
struct THasWorldMember<T, std::void_t<decltype(std::declval<T>().world)>>
    : std::true_type {};

template <typename T, typename = void>
struct THasCameraMember : std::false_type {};

template <typename T>
struct THasCameraMember<T, std::void_t<decltype(std::declval<T>().camera)>>
    : std::true_type {};

static_assert(!THasWorldMember<FWorldRenderRequest>::value,
              "common render requests must not expose the live world");
static_assert(!THasCameraMember<FWorldRenderRequest>::value,
              "common render requests must not expose the live camera");

bool Near(float lhs, float rhs)
{
    return std::fabs(lhs - rhs) < 0.0001f;
}

void Require(bool condition, const std::string& message)
{
    if (condition) return;
    std::cerr << "WorldRendererRoutingTest failure: " << message << '\n';
    std::exit(1);
}

std::string ReadSource(const char* path)
{
    std::ifstream input(path, std::ios::binary);
    assert(input && "routing topology source is missing");
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

std::size_t CountOccurrences(const std::string& text, const char* needle)
{
    std::size_t count = 0;
    for (std::size_t offset = 0;
         (offset = text.find(needle, offset)) != std::string::npos;
         offset += std::char_traits<char>::length(needle))
        ++count;
    return count;
}

bool HasValidRenderRouting(const std::string& editor, const std::string& game)
{
    if (CountOccurrences(editor, "renderer.Render(") != 1 ||
        CountOccurrences(game, "renderer.Render(") != 1 ||
        CountOccurrences(editor, "worldRenderer_.Render(") != 0 ||
        CountOccurrences(game, "worldRenderer_.Render(") != 0 ||
        CountOccurrences(editor, "viewportClient_.Draw(worldRenderer_)") != 1 ||
        CountOccurrences(game, "viewportClient_.Draw(worldRenderer_)") != 1) return false;

    const auto declaration = editor.find("void EditorEngine::Render()");
    if (declaration == std::string::npos) return false;
    const auto open = editor.find('{', declaration);
    if (open == std::string::npos) return false;
    std::size_t close = open;
    int depth = 0;
    for (; close < editor.size(); ++close) {
        if (editor[close] == '{') ++depth;
        else if (editor[close] == '}' && --depth == 0) break;
    }
    if (close == editor.size()) return false;
    const std::string body = editor.substr(open + 1, close - open - 1);
    const auto draw = body.find("viewportClient_.Draw(worldRenderer_);");
    const auto beginUI = body.find("uiFrame_.BeginFrame();");
    const auto drawUI = body.find("DrawUI();");
    const auto endUI = body.find("uiFrame_.EndFrame();");
    return draw != std::string::npos && beginUI != std::string::npos &&
        drawUI != std::string::npos && endUI != std::string::npos &&
        draw < beginUI && beginUI < drawUI && drawUI < endUI;
}

void CheckDirectionalLight()
{
    UWorld world;
    auto* sun = new UDirectionalLightComponent({.25f,.5f,1.f}, glm::vec3(2.f));
    auto* actor = new ALight(sun);
    actor->SetActorRotation({-90.f,0,0});
    actor->SetActorLocation({3,4,5});
    sun->castShadows = false;
    world.Spawn(actor);
    const auto text = FWorldSerializer::Save(world);
    Require(text.find("DirectionalLight") != std::string::npos, "missing directional type");
    std::unique_ptr<UWorld> loaded(FWorldSerializer::Load(text));
    Require(loaded && FWorldSerializer::Save(*loaded) == text, "directional light round trip");
    auto scene = ExtractRenderScene(*loaded, loaded->GetCamera());
    Require(scene.pointLights.empty() && scene.directionalLights.size() == 1, "sun introduced a default point light");
    const auto light = scene.directionalLights.front();
    Require(!light.castShadows && Near(light.direction.y, -1) && Near(light.sourceIntensity.x, .5f) &&
        Near(light.sourceIntensity.z, 2.f), "directional transform, source or shadow flag");
    scene.directionalLights.push_back({{0,-1,0}, glm::vec3(1), true});
    scene.directionalLights.push_back(scene.directionalLights.back());
    auto list = PackRenderLights(scene);
    Require(list.shadowSun == 1 && list.count == 3 && list.requestedSunShadows == 2, "first shadow-enabled sun");
    scene.pointLights.resize(15);
    list = PackRenderLights(scene);
    Require(list.points == 15 && list.count == 16 && list.shadowSun == -1, "combined light cap");

    scene.pointLights.resize(FRenderLightList::Capacity);
    list = PackRenderLights(scene);
    Require(list.points == list.Capacity && list.count == list.Capacity && list.shadowSun < 0,
            "sun displaced a point at the device limit");
    scene.directionalLights.erase(scene.directionalLights.begin());
    for (int submitted : {4, 5}) {
        scene.pointLights.resize(submitted);
        list = PackRenderLights(scene);
        const auto checkSlots = [&](auto& params) {
            list.SetRasterLights(params, 4);
            Require(params.uPointLightCount == 4 && params.uDirectionalLightBase == submitted &&
                    params.uDirectionalLightCount == 2 && list.shadowSun == submitted &&
                    params.uPointLightPositions[params.uDirectionalLightBase] == glm::vec3(0,1,0),
                    "device point clamp changed the sun offset");
        };
        FLightingShader::FParameters deferred;
        FForwardShader::FParameters forward;
        checkSlots(deferred);
        checkSlots(forward);
    }

    scene.camera = FRenderCamera{};
    FVulkanDevice device;
    const auto fitSun = [&] { return FitSunShadow(scene, {0,-1,0}, 1024, device.ClipSpaceCorrection()); };
    FRenderMeshInstance caster;
    caster.hasBounds = true;
    caster.boundsMin = {-1,-1,-6}; caster.boundsMax = {1,1,-4};
    scene.meshes.push_back(caster);
    auto ground = caster;
    ground.boundsMin = {-50,-1,-10}; ground.boundsMax = {50,-1,0};
    scene.meshes.push_back(ground);
    const auto fit = fitSun();
    for (int i = 0; i < 8; ++i) {
        const auto clip = fit.worldToClip * glm::vec4(i&1 ? 1.f : -1.f, i&2 ? 1.f : -1.f, i&4 ? -4.f : -6.f, 1.f);
        Require(std::abs(clip.x) < 1 && std::abs(clip.y) < 1 && clip.z > 0 && clip.z < 1, "sun caster outside map");
    }
    scene.meshes.emplace_back();
    Require(fitSun().worldToClip == fit.worldToClip, "empty placeholder expanded the shadow map");
    scene.meshes.pop_back();
    scene.camera.eye.x += .25f * fit.texelSize;
    const auto shifted = fitSun();
    Require(fit.worldToClip == shifted.worldToClip, "subtexel movement changed the shadow projection");
    scene.camera.eye.x += fit.texelSize;
    const auto stepped = fitSun();
    Require(Near(std::abs(stepped.worldToClip[3].x-fit.worldToClip[3].x), 2.f/1024), "sun grid did not advance by one texel");

    // A radial slice must retain its texel size during yaw and dolly.
    scene.camera.backward = glm::normalize(glm::vec3(.12f,0,1));
    scene.camera.right = glm::cross(scene.camera.up, scene.camera.backward);
    const auto yawed = fitSun();
    scene.camera.eye -= scene.camera.backward * 1.2f;
    const auto advanced = fitSun();
    Require(yawed.texelSize == fit.texelSize && advanced.texelSize == fit.texelSize,
            "camera rotation or forward translation changed shadow scale");
    const auto fixedCaster = glm::vec4(0,0,-5,1);
    for (const auto& moved : {yawed, advanced}) {
        const auto delta = glm::vec2((moved.worldToClip - fit.worldToClip) * fixedCaster) * 512.f;
        Require(Near(delta.x, std::round(delta.x)) && Near(delta.y, std::round(delta.y)),
                "static caster drifted between shadow texels");
    }

    // A caster directly above the target has identical shadow UVs even
    // though it is entirely outside the camera's top plane.
    auto hidden = caster;
    hidden.boundsMin.y += 100.f; hidden.boundsMax.y += 100.f;
    hidden.rasterVisible = IsRenderMeshVisible(scene.camera, hidden);
    Require(!hidden.rasterVisible, "fixture caster must be outside the frustum");
    scene.meshes.push_back(hidden);
    const auto offscreen = fitSun();
    const auto receiver = offscreen.worldToClip * fixedCaster;
    const auto projected = offscreen.worldToClip * glm::vec4(0,100,-5,1);
    Require(IsRenderMeshInClipVolume(hidden, offscreen.worldToClip), "offscreen caster was culled from sun shadow");
    Require(offscreen.texelSize == advanced.texelSize && projected.z > 0 && projected.z < receiver.z &&
            receiver.z < 1 && std::abs(projected.x) < 1 && std::abs(projected.y) < 1 &&
            glm::vec2(receiver) == glm::vec2(projected), "offscreen caster cannot shadow visible receiver");
}

void CheckNormalRouteSourceIsolation()
{
    const std::string editor = ReadSource("Engine/Editor/EditorEngine.cpp");
    const std::string game = ReadSource("Engine/Framework/GameEngine.cpp");
    const std::string renderer = ReadSource("Engine/Render/FSceneRenderer.cpp");
    const std::string engine = ReadSource("Engine/Framework/Engine.cpp");
    const std::string deprecatedHeader =
        ReadSource("Engine/Render/OpenGL/FDeprecatedWorldRenderExecutor.h");
    const std::string deprecatedSource =
        ReadSource("Engine/Render/OpenGL/FDeprecatedWorldRenderExecutor.cpp");
    const std::string softwareHeader = ReadSource("Engine/Render/OpenGL/URenderer.h");
    const std::string pureGPUHeader =
        ReadSource("Engine/Render/OpenGL/UMeshRayTracer.h");

    Require(HasValidRenderRouting(editor, game), "normal renderer routing and frame order");

    // Exercise the source checks on copies; production files stay untouched.
    auto withoutEnd = editor;
    const auto endCall = withoutEnd.find("uiFrame_.EndFrame();", withoutEnd.find("void EditorEngine::Render()"));
    Require(endCall != std::string::npos, "EndFrame mutation target exists");
    withoutEnd.erase(endCall, std::char_traits<char>::length("uiFrame_.EndFrame();"));
    Require(!HasValidRenderRouting(withoutEnd, game), "missing EndFrame must fail");
    auto withoutDrawUI = editor;
    const auto drawCall = withoutDrawUI.find("DrawUI();", withoutDrawUI.find("void EditorEngine::Render()"));
    Require(drawCall != std::string::npos, "DrawUI mutation target exists");
    withoutDrawUI.erase(drawCall, std::char_traits<char>::length("DrawUI();"));
    Require(!HasValidRenderRouting(withoutDrawUI, game), "missing DrawUI must fail");
    Require(!HasValidRenderRouting(editor + "\nworldRenderer_.Render(", game),
            "direct editor renderer call must fail");
    Require(!HasValidRenderRouting(editor, game + "\nworldRenderer_.Render("),
            "direct game renderer call must fail");

    const char* duplicateRouteSymbols[] = {
        "RenderWorldGPU", "renderMode_", "vpTex_", "glDrawPixels",
        "RasterShadedLegacyOutput", "UHybridPass", "FLegacyWorldRenderExecutor",
        "CPU framebuffer", "ReadPixels", "glReadPixels", "glTexImage",
        "glTexSubImage",
    };
    for (const char* symbol : duplicateRouteSymbols)
    {
        Require(editor.find(symbol) == std::string::npos,
                std::string("Editor normal route contains ") + symbol);
        Require(game.find(symbol) == std::string::npos,
                std::string("Game normal route contains ") + symbol);
        Require(renderer.find(symbol) == std::string::npos,
                std::string("FSceneRenderer normal route contains ") + symbol);
    }

    const char* legacyDependencies[] = {
        "ThreadPool.h", "UGBuffer.h", "URasterizer.h", "URenderer.h",
        "USkyHDRI.h",
    };
    for (const char* dependency : legacyDependencies)
        assert(renderer.find(dependency) == std::string::npos);

    assert(engine.find("glDrawPixels") == std::string::npos);
    assert(engine.find("glMatrixMode") == std::string::npos);
    assert(engine.find("glOrtho") == std::string::npos);

    assert(deprecatedHeader.find("CreateDeprecatedWorldRenderExecutor") !=
           std::string::npos);
    assert(deprecatedSource.find("FDeprecatedSoftwareRasterExecutor") !=
           std::string::npos);
    assert(deprecatedSource.find("URenderer") != std::string::npos);
    assert(deprecatedSource.find("FDeprecatedPureGPURayTracerExecutor") !=
           std::string::npos);
    assert(deprecatedSource.find("UMeshRayTracer") != std::string::npos);
    assert(softwareHeader.find("ENGINE_DEPRECATED") != std::string::npos);
    assert(softwareHeader.find("hardware raster") != std::string::npos);
    assert(pureGPUHeader.find("ENGINE_DEPRECATED") != std::string::npos);
    assert(pureGPUHeader.find("hardware raster plus ray-traced effects") !=
           std::string::npos);
}

void CheckDeprecatedOverrideFactoryIsExplicitAndLazy()
{
    std::unique_ptr<IDeprecatedWorldRenderExecutor> none =
        CreateDeprecatedWorldRenderExecutor(ELegacyRendererOverride::None);
    assert(!none);

    std::unique_ptr<IDeprecatedWorldRenderExecutor> software =
        CreateDeprecatedWorldRenderExecutor(
            ELegacyRendererOverride::SoftwareRasterizer);
    std::unique_ptr<IDeprecatedWorldRenderExecutor> pureGPU =
        CreateDeprecatedWorldRenderExecutor(
            ELegacyRendererOverride::PureGPURayTracer);
    assert(software);
    assert(pureGPU);
    assert(software.get() != pureGPU.get());
    Require(software->OverrideKind() ==
                ELegacyRendererOverride::SoftwareRasterizer,
            "SoftwareRasterizer factory branch returned the wrong implementation");
    Require(pureGPU->OverrideKind() ==
                ELegacyRendererOverride::PureGPURayTracer,
            "PureGPURayTracer factory branch returned the wrong implementation");
    assert(software->LifecycleStats().initializations == 0);
    assert(software->LifecycleStats().executions == 0);
    assert(software->LifecycleStats().shutdowns == 0);
    assert(pureGPU->LifecycleStats().initializations == 0);
    assert(pureGPU->LifecycleStats().executions == 0);
    assert(pureGPU->LifecycleStats().shutdowns == 0);
}

class FSpyWorldRenderExecutor final : public IWorldRenderExecutor
{
public:
    bool Execute(const FWorldRenderRequest& request) override
    {
        ++calls;
        scene = request.scene;
        target = &request.target;
        features = request.features;
        quality = request.quality;
        internalWidth = request.internalWidth;
        internalHeight = request.internalHeight;
        backend = request.backendSelection;
        plan = request.passPlan;
        return true;
    }

    int calls = 0;
    FRenderScene scene;
    const FRenderTarget* target = nullptr;
    FRenderFeatures features;
    FRenderQuality quality;
    int internalWidth = 0;
    int internalHeight = 0;
    FBackendSelection backend;
    std::vector<ERenderPass> plan;
};

void CheckHiddenActorsAndDepthPlan()
{
    auto meshA = std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(1.f)));
    auto meshB = std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(2.f)));
    FScene persistent; UWorld world;
    auto* hidden = new AActor; auto* hiddenMesh = new UMeshComponent; hiddenMesh->mesh = meshA.get(); hidden->SetMesh(hiddenMesh); world.Spawn(hidden);
    auto* visible = new AActor; auto* visibleMesh = new UMeshComponent; visibleMesh->mesh = meshB.get(); visible->SetMesh(visibleMesh); world.Spawn(visible);
    auto* hiddenPoint = new ALight(); hiddenPoint->SetActorLocation(glm::vec3(1.f,2.f,3.f));
    hiddenPoint->SetLightComponent(new PointLightComponent(glm::vec3(1.f,0.f,0.f), glm::vec3(2.f))); world.Spawn(hiddenPoint);
    auto* visiblePoint = new ALight(); visiblePoint->SetActorLocation(glm::vec3(4.f,5.f,6.f));
    visiblePoint->SetLightComponent(new PointLightComponent(glm::vec3(0.f,1.f,0.f), glm::vec3(3.f))); world.Spawn(visiblePoint);
    auto* hiddenEnvironment = new ALight();
    auto* environment = new EnvironmentLightComponent(glm::vec3(.2f,.4f,.6f), glm::vec3(2.f));
    environment->skyTexPath = "Content/hidden.hdr"; environment->horizonColor = glm::vec3(.8f); environment->skyExp = 7.f;
    hiddenEnvironment->SetLightComponent(environment); world.Spawn(hiddenEnvironment);
    UWorld noEnvironment;
    noEnvironment.GetScene().skyHDRI = world.GetScene().skyHDRI;
    const auto emptyScene = ExtractRenderScene(noEnvironment, noEnvironment.GetCamera());
    const auto defaultEnvironment = emptyScene.environment;
    auto spy = std::make_unique<FSpyWorldRenderExecutor>(); auto* observed = spy.get();
    FSceneRenderer renderer(std::move(spy)); FRenderTarget target = FRenderTarget::DefaultFramebuffer(64,64,9);
    FRenderFeatures features; features.rayTracing = false; FRenderQuality quality; FBackendSelection backend;
    FSceneViewOptions options; options.hiddenActors.insert(hidden);
    options.hiddenActors.insert(hiddenPoint); options.hiddenActors.insert(hiddenEnvironment);
    for (bool attach : {false, true}) {
        world.SetRenderScene(attach ? &persistent : nullptr);
        Require(renderer.Render(world,world.GetCamera(),target,features,quality,backend,9,&options), "hidden actor render request");
        Require(observed->scene.meshes.size()==1 && observed->scene.meshes[0].mesh==meshB.get(), "hidden actor excluded; other actor retained");
        Require(observed->scene.pointLights.size()==1 && observed->scene.pointLights[0].worldPosition==glm::vec3(4.f,5.f,6.f) &&
                observed->scene.pointLights[0].sourceIntensity==glm::vec3(0.f,3.f,0.f), "hidden point light excluded; other light retained");
        const auto& env = observed->scene.environment;
        Require(env.skyPath==defaultEnvironment.skyPath && env.tint==defaultEnvironment.tint && env.horizon==defaultEnvironment.horizon &&
                env.zenith==defaultEnvironment.zenith && env.exponent==defaultEnvironment.exponent, "hidden environment uses no-environment defaults");
        const auto pre=std::find(observed->plan.begin(),observed->plan.end(),ERenderPass::DepthPrePass);
        Require(pre!=observed->plan.end() && std::next(pre)!=observed->plan.end() && *std::next(pre)==ERenderPass::HardwareGBuffer, "DepthPrePass immediately precedes GBuffer");
        Require(std::find(observed->plan.begin(),observed->plan.end(),ERenderPass::RayTracedEffects)==observed->plan.end(), "RT off omits ray pass");
        options.hiddenActors.insert(visiblePoint);
        Require(renderer.Render(world,world.GetCamera(),target,features,quality,backend,9,&options), "all lights hidden render request");
        Require(observed->scene.usesDefaultPointLight == emptyScene.usesDefaultPointLight &&
                observed->scene.pointLights.size() == emptyScene.pointLights.size() &&
                observed->scene.pointLights[0].worldPosition == emptyScene.pointLights[0].worldPosition &&
                observed->scene.pointLights[0].sourceIntensity == emptyScene.pointLights[0].sourceIntensity,
                "all hidden point lights use the existing no-light fallback");
        options.hiddenActors.erase(visiblePoint);
    }
    features.rayTracing = true;
    backend.selected = ERayBackendKind::Vulkan;
    Require(renderer.Render(world,world.GetCamera(),target,features,quality,backend,9,&options,0), "Flat render request");
    Require(!observed->features.rayTracing &&
            std::find(observed->plan.begin(),observed->plan.end(),ERenderPass::RayTracedEffects)==observed->plan.end(),
            "Flat shading suppresses ray effects without changing authored features");
    Require(features.rayTracing, "Flat shading preserves authored RT setting");
    Require(renderer.Render(world,world.GetCamera(),target,features,quality,backend,9,&options,3), "PBR render request");
    Require(observed->scene.shadingModel == ERenderShadingModel::Pbr && observed->features.rayTracing &&
            std::find(observed->plan.begin(),observed->plan.end(),ERenderPass::RayTracedEffects)!=observed->plan.end(),
            "PBR extraction preserves deferred ray effects");
    world.SetRenderScene(nullptr);
}

void CheckSceneExtractionAndRouting()
{
    UWorld world;

    auto* first = new AActor();
    first->name = "First";
    first->SetActorLocation({2.0f, 3.0f, 4.0f});
    auto* meshComponent = new UMeshComponent();
    meshComponent->mesh = UMesh::GenerateCube({1.0f, 1.0f, 1.0f});
    meshComponent->hasMaterialOverride = true;
    meshComponent->materialOverride.baseColor = {0.2f, 0.4f, 0.6f};
    meshComponent->materialOverride.roughness = 0.3f;
    meshComponent->materialOverride.blendMode = EMaterialBlendMode::Translucent;
    meshComponent->materialOverride.opacity = 0.2f;
    meshComponent->materialOverride.refraction = 1.33f;
    meshComponent->materialOverride.transmittanceColor = {0.8f, 0.6f, 0.4f};
    meshComponent->materialOverride.transmittanceDistance = 2.5f;
    meshComponent->materialOverride.castRayTracedShadows = false;
    meshComponent->materialOverride.texData.assign(4096u, 123u);
    meshComponent->uvTiling = {3.0f, 5.0f};
    first->SetMesh(meshComponent);
    world.Spawn(first);

    world.GetScene().Actors.push_back(nullptr);
    auto* empty = new AActor();
    empty->name = "No mesh";
    world.Spawn(empty);

    auto* pointActor = new ALight();
    pointActor->name = "Point";
    pointActor->SetActorLocation({7.0f, 8.0f, 9.0f});
    pointActor->SetLightComponent(new PointLightComponent({0.5f, 0.25f, 0.75f}, glm::vec3(4.0f)));
    world.Spawn(pointActor);

    auto* environmentActor = new ALight();
    environmentActor->name = "Environment";
    auto* environment = new EnvironmentLightComponent({0.8f, 0.7f, 0.6f}, glm::vec3(2.0f));
    environment->skyTexPath.clear();
    environment->horizonColor = {0.1f, 0.2f, 0.3f};
    environment->zenithColor = {0.6f, 0.7f, 0.8f};
    environment->skyExp = 1.75f;
    environmentActor->SetLightComponent(environment);
    world.Spawn(environmentActor);
    auto* skyActor = new ALight();
    skyActor->name = "Sky override";
    auto* skyEnvironment = new EnvironmentLightComponent({0.1f, 0.1f, 0.1f}, glm::vec3(1.0f));
    skyEnvironment->skyTexPath = "Content/Sky/Actor.hdr";
    skyEnvironment->horizonColor = {0.9f, 0.9f, 0.9f};
    skyActor->SetLightComponent(skyEnvironment);
    world.Spawn(skyActor);
    world.GetScene().skyHDRI = "Content/Sky/Scene.hdr";

    ACamera& camera = world.GetCamera();
    camera.eye = {11.0f, 12.0f, 13.0f};
    camera.SetOrientation(22.0f, -13.0f);
    camera.SetFOV(67.0f, 2.0f);

    auto spy = std::make_unique<FSpyWorldRenderExecutor>();
    FSpyWorldRenderExecutor* observed = spy.get();
    FSceneRenderer renderer(std::move(spy));

    FRenderTarget target = FRenderTarget::DefaultFramebuffer(800, 400, 9);
    FRenderFeatures features;
    features.hardwareRaster = false; // normal rendering must normalize this on.
    features.rayTracing = true;
    features.rayTracedShadows = false;
    features.rayTracedGI = true;
    features.rayTracedReflections = false;
    FRenderQuality quality;
    quality.ssaa = 2;
    quality.ambientStrength = 0.35f;
    quality.giSamples = 17;
    FBackendSelection backend;
    backend.selected = ERayBackendKind::OpenGLCompatible;

    assert(renderer.Render(world, camera, target, features, quality, backend, 0, nullptr, 1));
    assert(observed->calls == 1);
    assert(observed->target == &target);
    assert(observed->target->Width() == 800 && observed->target->Height() == 400);
    assert(observed->internalWidth == 1600 && observed->internalHeight == 800);
    assert(observed->features.hardwareRaster);
    assert(!observed->features.rayTracing); // Gouraud does not execute ray effects.
    assert(!observed->features.rayTracedShadows);
    assert(observed->features.rayTracedGI);
    assert(!observed->features.rayTracedReflections);
    assert(observed->quality.ssaa == 2 && Near(observed->quality.ambientStrength, 0.35f));
    assert(observed->quality.giSamples == 17);
    assert(observed->backend.IsAvailable());
    assert(observed->plan == std::vector<ERenderPass>({
        ERenderPass::DepthPrePass,
        ERenderPass::HardwareGBuffer,
        ERenderPass::DiffuseIndirect,
        ERenderPass::Lights,
        ERenderPass::Present,
    }));

    assert(Near(observed->scene.camera.eye.x, 11.0f));
    assert(Near(observed->scene.camera.fovDegrees, 67.0f));
    assert(observed->scene.meshes.size() == 1);
    const FRenderMeshInstance& instance = observed->scene.meshes[0];
    assert(instance.mesh == meshComponent->mesh);
    assert(instance.objectIdentity == 1);
    assert(instance.materialOverrideIdentity == 1);
    assert(instance.shadingModel == ERenderShadingModel::Gouraud);
    assert(Near(instance.modelTransform[3].x, 2.0f));
    assert(instance.materialOverride.has_value());
    assert(instance.materialOverride->source == &meshComponent->materialOverride);
    assert(instance.materialOverride->baseColor == glm::vec3(0.2f, 0.4f, 0.6f));
    assert(instance.materialOverride->metallic == 0.0f);
    assert(Near(instance.materialOverride->roughness, 0.3f));
    assert(Near(instance.materialOverride->microOcclusion, 1.0f));
    assert(instance.materialOverride->blendMode == EMaterialBlendMode::Translucent);
    assert(Near(instance.materialOverride->opacity, 0.2f));
    assert(Near(instance.materialOverride->refraction, 1.33f));
    assert(instance.materialOverride->transmittanceColor == glm::vec3(0.8f, 0.6f, 0.4f));
    assert(Near(instance.materialOverride->transmittanceDistance, 2.5f));
    assert(!instance.materialOverride->castRayTracedShadows);
    assert(instance.materialOverride->source->texData.size() == 4096u);
    assert(observed->scene.materialsByIdentity.size() == 2u);
    assert(observed->scene.materialsByIdentity[0].source ==
           &meshComponent->materialOverride);
    assert(observed->scene.materialsByIdentity[1].source ==
           &meshComponent->mesh->material);
    assert(instance.materialSlots.size() == 1);
    assert(instance.materialSlots[0].source == &meshComponent->mesh->material);
    assert(instance.materialSlotIdentities.size() == 1);
    assert(instance.uvTiling == glm::vec2(3.0f, 5.0f));
    assert(observed->scene.pointLights.size() == 1);
    assert(!observed->scene.usesDefaultPointLight);
    assert(observed->scene.pointLights[0].worldPosition == glm::vec3(7.0f, 8.0f, 9.0f));
    assert(observed->scene.pointLights[0].sourceIntensity == glm::vec3(2.0f, 1.0f, 3.0f));
    assert(observed->scene.environment.skyPath == "Content/Sky/Actor.hdr");
    assert(observed->scene.environment.tint == glm::vec3(1.6f, 1.4f, 1.2f));
    assert(Near(observed->scene.environment.exponent, 1.75f));

    delete meshComponent->mesh;
    meshComponent->mesh = nullptr;
}

void CheckDefaultLightAndTargetValidation()
{
    UWorld world;
    auto spy = std::make_unique<FSpyWorldRenderExecutor>();
    FSpyWorldRenderExecutor* observed = spy.get();
    FSceneRenderer renderer(std::move(spy));
    FRenderFeatures features;
    features.rayTracing = true;
    features.rayTracedShadows = false;
    features.rayTracedGI = false;
    features.rayTracedReflections = false;
    features.rayTracedTranslucency = false;
    FRenderQuality quality;
    FBackendSelection backend;

    FRenderTarget target = FRenderTarget::DefaultFramebuffer(320, 200, 7);
    assert(target.IsValidForContext(7));
    assert(target.Resize(640, 360, 7));
    assert(target.Width() == 640 && target.Height() == 360);
    assert(target.Identity() == 0);
    assert(target.Kind() == ERenderTargetKind::DefaultFramebuffer);
    assert(!target.Resize(0, 360, 7));
    assert(target.Width() == 640 && target.Height() == 360);

    assert(renderer.Render(world, world.GetCamera(), target, features, quality, backend));
    assert(observed->calls == 1);
    assert(observed->scene.pointLights.size() == 1);
    assert(!observed->features.rayTracedTranslucency);
    assert(observed->scene.usesDefaultPointLight);
    assert(observed->scene.pointLights[0].worldPosition == glm::vec3(6.0f, 8.0f, 2.0f));
    assert(observed->plan == std::vector<ERenderPass>({
        ERenderPass::DepthPrePass,
        ERenderPass::HardwareGBuffer,
        ERenderPass::DiffuseIndirect,
        ERenderPass::Lights,
        ERenderPass::Present,
    }));

    FRenderTarget wrongGeneration = FRenderTarget::DefaultFramebuffer(10, 10, 8);
    assert(!renderer.Render(world, world.GetCamera(), wrongGeneration, features, quality, backend, 7));
    assert(observed->calls == 1);
    FRenderTarget invalid = FRenderTarget::DefaultFramebuffer(-1, 10, 7);
    assert(!renderer.Render(world, world.GetCamera(), invalid, features, quality, backend));
    assert(observed->calls == 1);
}

void CheckNeutralRayOutputs()
{
    const FRayEffectOutputs outputs;
    assert(!outputs.shadowMaskTarget.has_value());
    assert(!outputs.globalIlluminationTarget.has_value());
    assert(!outputs.opticalContributionTarget.has_value());

    FLogicalGBufferSample sample;
    sample.valid = true;
    sample.coverage = 1.0f;
    sample.depth = 0.5f;
    sample.objectIdentity = 4;
    sample.materialIdentity = 2;
    assert(sample.valid && sample.coverage == 1.0f && sample.depth == 0.5f);

    const FMaterialOpticalWeights mirrorFallback =
        ResolveMaterialOpticalWeights(false, 1.0f, 1.0f, 1.0f, false);
    const FMaterialOpticalWeights glassFallback =
        ResolveMaterialOpticalWeights(true, 0.0f, 0.0f, 1.0f, false);
    assert(Near(mirrorFallback.local, 1.0f) &&
           Near(mirrorFallback.mirror, 0.0f) &&
           Near(mirrorFallback.transmission, 0.0f));
    assert(Near(glassFallback.local, 1.0f) &&
           Near(glassFallback.mirror, 0.0f) &&
           Near(glassFallback.transmission, 0.0f));
}

void CheckRuntimeBackendChangesUseCurrentWorldRequest()
{
    UWorld world;
    auto spy = std::make_unique<FSpyWorldRenderExecutor>();
    FSpyWorldRenderExecutor* observed = spy.get();
    FSceneRenderer renderer(std::move(spy));
    FRenderTarget target = FRenderTarget::DefaultFramebuffer(64, 64, 3);
    FRenderFeatures features;
    features.rayTracing = true;
    FRenderQuality quality;

    FBackendSelection unavailableCompute;
    unavailableCompute.fallbackReason = "injected unavailable ray backend";
    assert(renderer.Render(world, world.GetCamera(), target, features, quality,
                           unavailableCompute));
    assert(observed->calls == 1);
    assert(observed->features.rayTracing); // authored request is preserved; plan is session-effective
    assert(observed->plan.size() == 5);

    FBackendSelection compatible;
    compatible.selected = ERayBackendKind::OpenGLCompatible;
    assert(renderer.Render(world, world.GetCamera(), target, features, quality,
                           compatible));
    assert(observed->calls == 2);
    assert(observed->features.rayTracing);
    assert(observed->plan.size() == 7);
    assert(observed->plan[2] == ERenderPass::RayTracedEffects);
}

UMesh* MakeTwoMaterialMesh()
{
    auto* mesh = new UMesh();
    mesh->vertices = {
        {{-0.9f, -0.8f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
        {{-0.1f, -0.8f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
        {{-0.5f,  0.8f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.5f, 1.0f}},
        {{ 0.1f, -0.8f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
        {{ 0.9f, -0.8f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
        {{ 0.5f,  0.8f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.5f, 1.0f}},
    };
    mesh->indices = {0, 1, 2, 3, 4, 5};
    Material red;
    red.baseColor = {1.0f, 0.0f, 0.0f};
    red.specular = 0.25f;
    red.texData = {255, 0, 0};
    red.texWidth = 1;
    red.texHeight = 1;
    red.texChannels = 3;
    Material green;
    green.baseColor = {0.0f, 1.0f, 0.0f};
    mesh->materials = {red, green};
    mesh->triMaterial = {0, 1};
    mesh->FinalizeGeometry();
    return mesh;
}

void CheckMultiMaterialSlotsAndOverridePrecedence()
{
    UWorld world;
    auto* actor = new AActor();
    auto* component = new UMeshComponent();
    component->mesh = MakeTwoMaterialMesh();
    actor->SetMesh(component);
    world.Spawn(actor);

    auto spy = std::make_unique<FSpyWorldRenderExecutor>();
    FSpyWorldRenderExecutor* observed = spy.get();
    FSceneRenderer renderer(std::move(spy));
    FRenderTarget target = FRenderTarget::DefaultFramebuffer(64, 64, 5);
    FRenderFeatures features;
    FRenderQuality quality;
    FBackendSelection backend;
    assert(renderer.Render(world, world.GetCamera(), target, features, quality, backend));

    assert(observed->scene.meshes.size() == 1);
    const FRenderMeshInstance& slots = observed->scene.meshes.front();
    assert(!slots.materialOverride.has_value());
    assert(slots.materialOverrideKind == ERenderMaterialOverrideKind::None);
    assert(slots.materialOverrideIdentity == 0);
    assert(slots.materialSlots.size() == 2);
    assert(slots.materialSlotIdentities.size() == 2);
    assert(slots.materialSlotIdentities[0] != slots.materialSlotIdentities[1]);
    assert(slots.triangleMaterialSlots == &component->mesh->triMaterial);
    assert(slots.triangleMaterialSlotCount == 2);
    assert(slots.materialSlots[0].source == &component->mesh->materials[0]);
    assert(slots.materialSlots[1].source == &component->mesh->materials[1]);
    const unsigned char* originalTextureBytes =
        component->mesh->materials[0].texData.data();
    assert(slots.materialSlots[0].source->texData.data() == originalTextureBytes);
    assert(slots.materialSlots[0].source->texData.size() == 3);

    FTransform transform;
    transform.viewport = FTransform::MakeViewport(64, 64);
    UGBuffer gbuffer;
    gbuffer.Init(64, 64);
    gbuffer.Clear();
    URasterizer rasterizer;
    rasterizer.nearClip = false; // identity projection in this isolated raster test
    rasterizer.DrawMeshGBuffer(*component->mesh, transform, glm::vec3(0.25f),
                               gbuffer, 0, 0, 63, 63, true, nullptr);
    bool foundRed = false;
    bool foundGreen = false;
    for (std::size_t i = 0; i < gbuffer.depth.size(); ++i)
    {
        if (gbuffer.depth[i] >= 1.0f) continue;
        assert(gbuffer.specular[i] == glm::vec3(gbuffer.albedo[i].r > 0.f ? 0.02f : 0.04f));
        foundRed = foundRed || gbuffer.albedo[i] == glm::vec3(1.0f, 0.0f, 0.0f);
        foundGreen = foundGreen || gbuffer.albedo[i] == glm::vec3(0.0f, 1.0f, 0.0f);
    }
    assert(foundRed && foundGreen);

    component->hasMaterialOverride = true;
    component->materialOverride.baseColor = {0.0f, 0.0f, 1.0f};
    assert(renderer.Render(world, world.GetCamera(), target, features, quality, backend));
    const FRenderMeshInstance& overridden = observed->scene.meshes.front();
    assert(overridden.materialOverride.has_value());
    assert(overridden.materialOverrideKind ==
           ERenderMaterialOverrideKind::ComponentOverride);
    assert(overridden.materialOverride->source == &component->materialOverride);
    assert(overridden.materialOverride->baseColor == glm::vec3(0.0f, 0.0f, 1.0f));
    assert(overridden.materialSlots.size() == 2);

    gbuffer.Clear();
    rasterizer.DrawMeshGBuffer(*component->mesh, transform,
                               overridden.materialOverride->baseColor,
                               gbuffer, 0, 0, 63, 63, true,
                               overridden.materialOverride->source);
    bool foundCovered = false;
    for (std::size_t i = 0; i < gbuffer.depth.size(); ++i)
    {
        if (gbuffer.depth[i] >= 1.0f) continue;
        foundCovered = true;
        assert(gbuffer.albedo[i] == glm::vec3(0.0f, 0.0f, 1.0f));
    }
    assert(foundCovered);

    Material shared;
    shared.baseColor = {0.75f, 0.25f, 0.5f};
    component->sharedMaterial = &shared;
    assert(renderer.Render(world, world.GetCamera(), target, features, quality, backend));
    const FRenderMeshInstance& sharedOverride = observed->scene.meshes.front();
    assert(sharedOverride.materialOverrideKind ==
           ERenderMaterialOverrideKind::SharedMaterial);
    assert(sharedOverride.materialOverride->source == &shared);
    assert(sharedOverride.materialOverride->baseColor == shared.baseColor);

    delete component->mesh;
    component->mesh = nullptr;
}

class FFakeRenderTargetAdapter final : public IRenderTargetGLAdapter
{
public:
    std::uint64_t activeGeneration = 1;
    unsigned nextIdentity = 10;
    int allocations = 0;
    int deletions = 0;
    int captures = 0;
    int binds = 0;
    int restores = 0;
    FRenderTargetBindingState restoredState;

    std::uint64_t ActiveContextGeneration() const noexcept override
    {
        return activeGeneration;
    }

    bool AllocateTextureViewport(int, int, FRenderTargetAttachments& out) override
    {
        ++allocations;
        out.framebuffer = nextIdentity++;
        out.colorTexture = nextIdentity++;
        out.depthAttachment = nextIdentity++;
        return true;
    }

    void DeleteTextureViewport(const FRenderTargetAttachments&) noexcept override
    {
        ++deletions;
    }

    FRenderTargetBindingState CaptureBindingState() override
    {
        ++captures;
        FRenderTargetBindingState state;
        state.framebuffer = 77;
        state.viewport[0] = 1;
        state.viewport[1] = 2;
        state.viewport[2] = 3;
        state.viewport[3] = 4;
        return state;
    }

    void BindTarget(unsigned, int, int) override { ++binds; }

    void RestoreBindingState(const FRenderTargetBindingState& state) noexcept override
    {
        ++restores;
        restoredState = state;
    }
};

class FFakeDeprecatedExecutor final : public IDeprecatedWorldRenderExecutor
{
public:
    explicit FFakeDeprecatedExecutor(FFakeRenderTargetAdapter& adapter) : adapter_(adapter) {}
    bool Ready() const noexcept override { return true; }
    ELegacyRendererOverride OverrideKind() const noexcept override { return ELegacyRendererOverride::SoftwareRasterizer; }
    const FDeprecatedWorldRenderExecutorStats& LifecycleStats() const noexcept override { return stats_; }
    bool ExecuteBound(const FWorldRenderRequest&) override {
        observedBinding = adapter_.binds == 1 && adapter_.restores == 0;
        return true;
    }
    bool observedBinding = false;
private:
    FFakeRenderTargetAdapter& adapter_;
    FDeprecatedWorldRenderExecutorStats stats_;
};

void CheckLegacyTargetBinding()
{
    FFakeRenderTargetAdapter adapter;
    FRenderTarget target=FRenderTarget::TextureViewport(32,16,1,adapter);
    FRenderScene scene; FWorldRenderRequest request{scene,target,{}, {},32,16,{}, {}};
    FFakeDeprecatedExecutor legacy(adapter);
    Require(legacy.Execute(request) && legacy.observedBinding && adapter.restores == 1,
            "legacy executor binds its target and restores it after drawing");
    auto spy=std::make_unique<FSpyWorldRenderExecutor>(); auto* observed=spy.get();
    FSceneRenderer renderer(std::move(spy)); UWorld world; FRenderFeatures features; FRenderQuality quality; FBackendSelection backend;
    Require(renderer.Render(world,world.GetCamera(),target,features,quality,backend,1) && observed->target == &target &&
            adapter.binds == 1 && adapter.restores == 1,
            "common renderer passes its target to the executor without GL binding");
}

void CheckRenderTargetGenerationAwareLifetime()
{
    FFakeRenderTargetAdapter adapter;
    {
        FRenderTarget target = FRenderTarget::TextureViewport(32, 16, 1, adapter);
        assert(target.IsValid());
        target.Release();
        assert(adapter.deletions == 1);
    }

    adapter.deletions = 0;
    {
        FRenderTarget stale = FRenderTarget::TextureViewport(32, 16, 1, adapter);
        adapter.activeGeneration = 2;
        stale.Release();
        assert(adapter.deletions == 0);
    }

    adapter.activeGeneration = 3;
    adapter.deletions = 0;
    {
        FRenderTarget staleDestructor =
            FRenderTarget::TextureViewport(32, 16, 3, adapter);
        adapter.activeGeneration = 4;
    }
    assert(adapter.deletions == 0);

    adapter.activeGeneration = 5;
    adapter.deletions = 0;
    {
        FRenderTarget resized = FRenderTarget::TextureViewport(32, 16, 5, adapter);
        adapter.activeGeneration = 6;
        assert(resized.Resize(64, 32, 6));
        assert(adapter.deletions == 0);
        resized.Release();
        assert(adapter.deletions == 1);
    }

    adapter.activeGeneration = 7;
    adapter.restores = 0;
    {
        FRenderTarget source = FRenderTarget::TextureViewport(32, 16, 7, adapter);
        assert(source.Begin());
        FRenderTarget moved(std::move(source));
        moved.End();
        assert(adapter.restores == 1);
        assert(adapter.restoredState.framebuffer == 77);
        assert(adapter.restoredState.viewport[0] == 1);
        assert(adapter.restoredState.viewport[3] == 4);
    }
}
} // namespace

int main()
{
    CheckDirectionalLight();
    CheckNormalRouteSourceIsolation();
    CheckDeprecatedOverrideFactoryIsExplicitAndLazy();
    CheckHiddenActorsAndDepthPlan();
    CheckSceneExtractionAndRouting();
    CheckDefaultLightAndTargetValidation();
    CheckNeutralRayOutputs();
    CheckRuntimeBackendChangesUseCurrentWorldRequest();
    CheckMultiMaterialSlotsAndOverridePrecedence();
    CheckRenderTargetGenerationAwareLifetime();
    CheckLegacyTargetBinding();
    std::cout << "WorldRendererRoutingTest passed\n";
    return 0;
}
