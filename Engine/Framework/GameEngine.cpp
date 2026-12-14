#include "GameEngine.h"
#include "../UI/FDemoHUD.h"
#include "../UI/UCanvasPanel.h"

#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include <GL/glew.h>
#else
#define GLFW_INCLUDE_NONE
#endif
#include <cstdio>

#include "UWorld.h"
#include "UScene.h"
#include "ACamera.h"
#include "UPhysicsWorld.h"
#include "FWorldSerializer.h"
#include "FIniFile.h"
#include "FRenderQualitySettings.h"
#include "FRenderQualityCVars.h"
#include "FConsoleManager.h"
#include "../RHI/Vulkan/FVulkanDevice.h"

namespace { FRenderQuality* gGameQuality = nullptr; }

GameEngine::~GameEngine()
{
    if (gGameQuality == &renderQuality_) gGameQuality = nullptr;
}

void GameEngine::OnStartup()
{
    if (demoHUD_) WidgetApp().AddToViewport(FDemoHUD::Create());
    if (VulkanDevice()) worldRenderer_.SetDevice(*VulkanDevice());
    worldRenderer_.Init();
    backbufferTarget_ = FRenderTarget::DefaultFramebuffer(Width(), Height(), ContextGeneration(), !VulkanDevice());
    FRenderQualityCVars::Register("Game");
    gGameQuality = &renderQuality_;
    static bool sinkRegistered = false;
    if (!sinkRegistered) {
        FConsoleManager::Get().RegisterConsoleVariableSink([] {
            if (gGameQuality) *gGameQuality = FRenderQualityCVars::Read("Game");
        });
        sinkRegistered = true;
    }
    FRenderQuality quality{};
    quality.features = proj_.defaultRenderFeatures;
    FIniFile defaults;
    if (defaults.LoadFromFile("Setting/DefaultGame.ini"))
        quality = ReadRenderQuality(defaults, "Render", quality);
    FIniFile overrides;
    if (overrides.LoadFromFile("Config/GameSettings.ini"))
        quality = ReadRenderQuality(overrides, "Render", quality);
    FIniFile profiles;
    if (profiles.LoadFromFile("Setting/RenderProfiles.ini"))
        quality = ReadRenderQuality(profiles, "Game", quality);
    FRenderQualityCVars::Write("Game", quality);
    renderQuality_ = quality;
}

void GameEngine::OnShutdown()
{
    if (gGameQuality == &renderQuality_) gGameQuality = nullptr;
    worldRenderer_.Shutdown();
    backbufferTarget_.Release();
}

UWorld* GameEngine::WorldSetting()
{
    // Empty path -> let Engine::Run boot the .proj's StartupWorld (data-driven).
    if (worldPath_.empty())
    {
        std::printf("[Game] no explicit world -- using project StartupWorld.\n");
        return nullptr;
    }
    UWorld* w = FWorldSerializer::LoadFromFile(worldPath_.c_str(), proj_.defaultRenderFeatures);
    if (!w)
    {
        std::printf("[Game] could not load '%s' -- starting empty.\n", worldPath_.c_str());
        w = new UWorld();
        return w;
    }
    std::printf("[Game] loaded '%s' (%d actors)\n",
                worldPath_.c_str(), (int)w->GetScene().Actors.size());
    return w;
}

void FGameViewportClient::Draw(FSceneRenderer& renderer) { engine_.RenderViewport(renderer); }
void GameEngine::Render() { viewportClient_.Draw(worldRenderer_); }
void GameEngine::RenderViewport(FSceneRenderer& renderer)
{
    UWorld* w = World();
    if (!w || Width() <= 0 || Height() <= 0) return;

    UScene&  scene = w->GetScene();
    ACamera& cam   = w->GetCamera();
    scene.width  = Width();
    scene.height = Height();

    // The .world load restored eye/yaw/pitch/fov; recompute the frustum planes
    // for the current window aspect (FWorldSerializer does not store l/r/b/t).
    cam.SetOrientation(cam.yaw, cam.pitch);
    cam.SetFOV(cam.fov, (float)Width() / (float)Height());

    if (!backbufferTarget_.Resize(Width(), Height(), ContextGeneration())) return;
    const auto resolved = ResolveRenderFeatures(renderQuality_.features, renderQuality_.shadingModel,
                                                std::nullopt, scene.renderOverrides);
    auto features=resolved.features;
    const FBackendSelection& backend = RayTracingBackendSelection();
    renderer.Render(*w, cam, backbufferTarget_, features,
                    renderQuality_, backend, ContextGeneration(), nullptr, resolved.shadingModel);
}
