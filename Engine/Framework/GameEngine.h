#pragma once
#include "Engine.h"
#include "FSceneRenderer.h"
#include "FViewportClient.h"
#include <string>

// ---------------------------------------------------------------------------
// GameEngine (P9) — the standalone GAME runtime: an Engine with NO editor/ImGui.
// It loads a .world, runs the world lifecycle (BeginPlay -> physics + actor tick),
// and renders it with the world's named render features via FSceneRenderer.
//
// This is what `Test.exe --game <world>` launches, what the editor's
// "Play (Window)" spawns as a separate process, and what a packaged game
// double-clicks into. Keep it dependency-light (no Editor/ImGui linkage).
// ---------------------------------------------------------------------------
class GameEngine : public Engine
{
public:
    explicit GameEngine(std::string worldPath) : worldPath_(std::move(worldPath)) {}
    ~GameEngine() override;
    void SetDemoHUD(bool enabled) { demoHUD_=enabled; }
    FWorldRendererStats RendererStats() const { return worldRenderer_.Stats(); }

protected:
    void    OnStartup() override;     // init the world renderer (GPU passes)
    void    OnShutdown() override;
    UWorld* WorldSetting() override;  // load worldPath_ (.world) -> UWorld
    void    Render() override;        // render per the world's render mode
    bool    DrawsVulkanScene() const override { return true; }

private:
    friend class FGameViewportClient;
    void RenderViewport(FSceneRenderer& renderer);
    bool demoHUD_ = false;
    std::string    worldPath_;
    FSceneRenderer worldRenderer_;
    FGameViewportClient viewportClient_{*this};
    FRenderTarget  backbufferTarget_;
    FRenderQuality renderQuality_;
};
