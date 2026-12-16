#pragma once

#include "FProjectDescriptor.h"
#include "../UI/FWidgetApplication.h"
#include "../UI/FWidgetRenderer.h"
#include "USubsystemManager.h"
#include "../Render/FGraphicsCapabilities.h"
#include "../RHI/RHIDefinitions.h"
#include <cstdint>
#include <memory>

struct GLFWwindow;
class  UWorld;
class FScene;
enum class EWorldKind;
class FEngineLoop;
class FVulkanDevice;
class FOpenGLDevice;
enum class EVulkanInitResult;
class IUIFrame;
struct FInputState;

// ---------------------------------------------------------------------------
// Engine (E1–E4) — runtime that absorbs the GLFW window + GL context + main
// loop + resize, and drives a project/world lifecycle.
//
// Minimal use (single-draw demo):
//     MyApp app;                       // overrides Render()
//     if (!app.Init()) return -1;
//     return app.Run();                // no project -> just loops Render()
//
// Full lifecycle (project + world):
//     MyGame game;                     // overrides WorldSetting()
//     if (!game.Init()) return -1;
//     return game.Run("My.proj");      // load .proj -> build world -> loop
//
// Run() flow:  OnStartup -> WorldSetting -> subsystems.InitAll ->
//              world.BeginPlay -> loop{ TickAll -> world.Tick -> Render -> audio } ->
//              world.EndPlay -> subsystems.ShutdownAll.
// No global state: the resize callback dispatches through a GLFW user-pointer
// trampoline to a member.
// ---------------------------------------------------------------------------
class Engine
{
public:
    struct FScreenshotResult { bool complete = false; bool ok = false; std::string error; };
    enum class Role { Game, Editor };
    explicit Engine(Role role = Role::Game);
    virtual ~Engine();

    bool Init(int width = 1024, int height = 1024, const char* title = "Engine");
    ERHIBackend RHIBackend() const { return rhiBackend_; }
    std::shared_ptr<FScreenshotResult> RequestScreenshot(const std::string& pngPath);
    bool FlushScreenshots(const std::shared_ptr<FScreenshotResult>& result, std::string& error);
    std::uint32_t VulkanValidationMessageCount() const;
    std::uint32_t VulkanMinimizedFrameCount() const;
    FVulkanDevice* VulkanDevice() const { return vulkanDevice_.get(); }
    EVulkanInitResult VulkanInitResult() const { return vulkanInitResult_; }
    int  Run(const char* projPath = nullptr);   // nullptr -> defaults, no world

    // Unsynchronized. Read inside a render command and flush before consuming its copy.
    FWidgetRenderer::FStats WidgetStats_RenderThread() const {
        return widgetRenderer_ ? widgetRenderer_->LastStats() : FWidgetRenderer::FStats{};
    }
    FWidgetApplication& WidgetApp() { return widgetApp_; }
    const FGraphicsCapabilities& GraphicsCapabilities() const { return graphicsCapabilities_; }
    const FBackendSelection& RayTracingBackendSelection() const { return backendSelection_; }
    std::uint64_t ContextGeneration() const { return contextGeneration_; }

protected:
    struct FStagedRenderScene {
        UWorld* world = nullptr;
        std::unique_ptr<FScene> scene;
        ~FStagedRenderScene();
    };
    std::unique_ptr<FStagedRenderScene> PrepareRenderScene(UWorld* world);
    void CommitRenderScene(std::unique_ptr<FStagedRenderScene> staged);
    void BootWorld(const std::string& projectRoot);
    void AttachRenderScene(UWorld* world);
    void DetachRenderScene();
    bool SwitchRequestedLevel(UWorld*& world, EWorldKind kind);
    virtual void ProcessRequestedLevel();
    virtual bool OnWindowCloseRequested() { return true; }
    // ---- hooks (override in the app) ----
    virtual void    OnStartup() {}              // once, after GL is ready
    virtual void    OnShutdown() {}             // finish derived worlds before subsystem shutdown
    virtual UWorld* WorldSetting() { return nullptr; } // build world + spawn (code hook)
    virtual void    Tick(float dt);             // world tick, Render(), then audio update
    virtual void    TickEditorObjects(float) {}
    virtual UWorld* TickWorld() { return role_ == Role::Game ? world_ : nullptr; }
    virtual UWorld* EndOfFrameUpdateWorld() { return world_; }
    virtual IUIFrame* UIFrame() { return nullptr; }
    virtual void FilterWorldInput(FInputState&) {}
    virtual void FilterWidgetInput(FInputSnapshot&) {}
    virtual void BeforeFrame() {}              // window work after the previous Present was queued
    virtual void    Render() {}                 // draw the frame (every frame)
    virtual bool    DrawsVulkanScene() const { return false; }
    virtual void    OnResize(int /*w*/, int /*h*/) {}

    int  Width()  const { return width_; }
    int  Height() const { return height_; }
    bool KeyDown(int glfwKey) const;            // wraps glfwGetKey (app input)
    UWorld* World() const { return world_; }

    GLFWwindow*        window_ = nullptr;
    int                width_  = 1024;
    int                height_ = 1024;
    FProjectDescriptor proj_;
    UWorld*            world_ = nullptr;
    USubsystemManager  subsystems_;

private:
    FWidgetApplication widgetApp_;
    std::unique_ptr<FWidgetRenderer> widgetRenderer_;
    std::unique_ptr<FScene> renderScene_;
    UWorld* renderSceneWorld_ = nullptr;
    const Role role_;
    void cleanupGraphics();
    void resolveRayTracingBackend();
    void handleResize(int w, int h);
    static void resizeTrampoline(GLFWwindow* win, int w, int h);

    friend class FEngineLoop;
    void Start(const char* projPath);
    void Stop();
    bool startupBegun_ = false;
    bool glfwInitialized_ = false;
    ERHIBackend rhiBackend_ = ERHIBackend::Vulkan;
    bool volkInitialized_ = false;
    bool forceOpenGL_ = false;
    EVulkanInitResult vulkanInitResult_;
    std::string initialWindowTitle_;
    std::unique_ptr<FVulkanDevice> vulkanDevice_;
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
    std::unique_ptr<FOpenGLDevice> screenshotDevice_;
#endif
    std::uint32_t vulkanValidationMessages_ = 0;
    FGraphicsCapabilities graphicsCapabilities_;
    FBackendSelection backendSelection_;
    std::uint64_t contextGeneration_ = 0;
};
