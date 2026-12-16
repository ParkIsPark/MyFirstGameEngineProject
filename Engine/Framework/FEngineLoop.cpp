#include "FEngineLoop.h"
#include "Engine.h"
#include "UWorld.h"
#include "../RHI/Vulkan/FVulkanDevice.h"
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include "../RHI/OpenGL/FOpenGLDevice.h"
#endif

#include <algorithm>
#include <exception>
#include <iostream>
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include <GL/glew.h>
#else
#define GLFW_INCLUDE_NONE
#endif
#define GLFW_DLL
#include <GLFW/glfw3.h>

namespace
{
class FNullUIFrame final : public IUIFrame
{
public:
    void BeginFrame() override {}
    void EndFrame() override {}
};
}

bool ShouldQuitGame(const FInputState& input)
{
    return input.Key(GLFW_KEY_ESCAPE) || input.Key(GLFW_KEY_Q);
}

int FEngineLoop::Init(Engine& engine)
{
    engine_ = &engine;
    engine_->Start(projectPath_);
    FInputState::InstallUICallbacks(engine_->window_);
    lastTime_ = glfwGetTime();
    return 0;
}

bool FEngineLoop::SubmitGameWidgets()
{
    if (engine_->role_ != Engine::Role::Game) return false;
    auto list = engine_->WidgetApp().TakeDrawList();
    if (!list || list->elements.empty() || engine_->width_ <= 0 || engine_->height_ <= 0) return false;
    SubmitRenderingCommand("DrawUI", [engine = engine_, list = std::move(list), width = engine_->width_, height = engine_->height_] {
        auto* vk = engine->VulkanDevice();
        FRHIDevice* device = vk;
        FRHITexture* target = nullptr;
        if (device) {
            target = device->BackbufferTexture();
            // Legacy default-target rendering copies over the swapchain at Present.
            if (!target || vk->UsesLegacyPresentCopy()) return;
        }
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
        else {
            if (!engine->screenshotDevice_)
                engine->screenshotDevice_ = std::make_unique<FOpenGLDevice>(engine->ContextGeneration());
            device = engine->screenshotDevice_.get();
        }
#endif
        if (!device) return;
        auto commands = device->CreateCommandList();
        if (!commands) return;
        if (vk && !vk->BackbufferStored()) {
            FRHIRenderPassDesc pass;
            pass.width = target->Desc().width;
            pass.height = target->Desc().height;
            pass.colors.push_back({target, ERHILoadOp::Clear, ERHIStoreOp::Store, {0.05f,0.15f,0.30f,1.0f}});
            commands->BeginRenderPass(pass);
            commands->EndRenderPass();
        }
        if (!engine->widgetRenderer_) engine->widgetRenderer_ = std::make_unique<FWidgetRenderer>(*device);
        engine->widgetRenderer_->Render(*commands, *list, target, {width, height});
    });
    return true;
}

void FEngineLoop::Tick()
{
    engine_->BeforeFrame();
    engine_->ProcessRequestedLevel();
    const auto frameTiming = BeginRenderFrameTiming();
    const double now = glfwGetTime();
    const float dt = (std::min)(static_cast<float>(now - lastTime_), kMaxDeltaSeconds);
    lastTime_ = now;
    glfwPollEvents();
    if (!finalCapture_ && glfwWindowShouldClose(engine_->window_) && !engine_->OnWindowCloseRequested())
        glfwSetWindowShouldClose(engine_->window_, GLFW_FALSE);
    input_ = FInputState::Capture(engine_->window_, input_);
    if (!finalCapture_ && glfwWindowShouldClose(engine_->window_)) return;

    FInputState worldInput = input_;
    if (engine_->role_ == Engine::Role::Game && engine_->WidgetApp().HasRoots()) {
        int width=0,height=0; glfwGetWindowSize(engine_->window_,&width,&height);
        engine_->WidgetApp().SetViewportRect({0,0},{(float)width,(float)height});
    }
    if ((engine_->role_ == Engine::Role::Game || engine_->TickWorld()) &&
        (engine_->role_ == Engine::Role::Editor || engine_->WidgetApp().NeedsInputRouting())) {
        FInputSnapshot snapshot; snapshot.world=input_; snapshot.cursor=input_.Cursor();
        snapshot.edges=input_.Edges();
        snapshot.pointerCancelled=!input_.HasMousePosition();
        snapshot.scroll=input_.Scroll(); snapshot.chars=input_.Characters();
        for(int i=0;i<3;++i) { snapshot.down[i]=input_.MouseButton(i); snapshot.pressed[i]=input_.MousePressed(i); snapshot.released[i]=input_.MouseReleased(i); }
        int mods=0;
        if(input_.Key(GLFW_KEY_LEFT_SHIFT)||input_.Key(GLFW_KEY_RIGHT_SHIFT)) mods|=GLFW_MOD_SHIFT;
        if(input_.Key(GLFW_KEY_LEFT_CONTROL)||input_.Key(GLFW_KEY_RIGHT_CONTROL)) mods|=GLFW_MOD_CONTROL;
        if(input_.Key(GLFW_KEY_LEFT_ALT)||input_.Key(GLFW_KEY_RIGHT_ALT)) mods|=GLFW_MOD_ALT;
        if(input_.Key(GLFW_KEY_LEFT_SUPER)||input_.Key(GLFW_KEY_RIGHT_SUPER)) mods|=GLFW_MOD_SUPER;
        for(int key=GLFW_KEY_SPACE;key<=GLFW_KEY_LAST;++key) {
            if(input_.KeyPressed(key)) snapshot.keyDowns.push_back({key,mods});
            if(input_.KeyReleased(key)) snapshot.keyUps.push_back({key,mods});
        }
        engine_->FilterWidgetInput(snapshot);
        worldInput=engine_->WidgetApp().RouteInput(snapshot).world;
    }
    if (!finalCapture_ && engine_->role_ == Engine::Role::Game &&
        ShouldQuitGame(worldInput)) {
        glfwSetWindowShouldClose(engine_->window_, GLFW_TRUE); return;
    }

    if (engine_->RHIBackend() == ERHIBackend::Vulkan) {
        const bool minimized = glfwGetWindowAttrib(engine_->window_, GLFW_ICONIFIED) == GLFW_TRUE;
        if (minimized && (engine_->width_ != 0 || engine_->height_ != 0)) {
            engine_->handleResize(0, 0);
            std::cout << "[Vulkan] minimized; skipping presentation\n";
        } else if (!minimized && (engine_->width_ == 0 || engine_->height_ == 0)) {
            int width = 0, height = 0;
            glfwGetFramebufferSize(engine_->window_, &width, &height);
            if (width > 0 && height > 0) engine_->handleResize(width, height);
        }
        auto* device = engine_->vulkanDevice_.get();
        const bool scene=engine_->role_ == Engine::Role::Editor || engine_->DrawsVulkanScene();
        const bool editor=engine_->role_ == Engine::Role::Editor;
        SubmitRenderingCommand("VulkanBeginFrame", [device,editor] {
            if (!device->BeginFrame() || !editor) return;
            auto* target=device->BackbufferTexture();
            auto commands=device->CreateCommandList();
            if (!target || !commands) return;
            commands->Transition(*target,ERHIAccess::Undefined,ERHIAccess::RenderTarget);
            FRHIRenderPassDesc pass; pass.width=target->Desc().width; pass.height=target->Desc().height;
            FRHIColorAttachment color; color.texture=target; color.load=ERHILoadOp::Clear; color.clear={0.f,0.f,0.f,1.f};
            pass.colors.push_back(color); commands->BeginRenderPass(pass); commands->EndRenderPass();
        });
        if (UWorld* world=engine_->TickWorld()) { engine_->FilterWorldInput(worldInput); world->SetInput(worldInput); }
        engine_->Tick(dt);
        const bool widgets = SubmitGameWidgets();
        SubmitRenderingCommand("VulkanPresent", [device,scene,widgets] {
            if (scene || widgets) device->PresentRendered();
            else { static constexpr float color[4]={0.05f,0.15f,0.30f,1.0f}; device->ClearAndPresent(color); }
        });
        frameSync_.Sync();
        return;
    }

#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
    SubmitRenderingCommand("ClearBackbuffer", [frameTiming] { BeginRenderWork(frameTiming); glClear(GL_COLOR_BUFFER_BIT); });
    IUIFrame* ui = engine_->UIFrame();
    FNullUIFrame noUI;
    if (!ui) ui = &noUI;
    ui->BeginFrame();
    if (UWorld* world = engine_->TickWorld())
    {
        engine_->FilterWorldInput(worldInput);
        world->SetInput(worldInput);
    }
    engine_->Tick(dt);
    SubmitGameWidgets();
    ui->EndFrame();
    GLFWwindow* const window = engine_->window_;
    EndGameWork(frameTiming);
    Engine* const engine=engine_; const int width=engine_->width_, height=engine_->height_;
    SubmitRenderingCommand("Present", [window,engine,width,height] {
        if(engine->screenshotDevice_) { engine->screenshotDevice_->CapturePendingBackbuffer(width,height); engine->screenshotDevice_->PumpReadbacks(); }
        glfwSwapBuffers(window);
        if (RenderPresentErrorChecking() && glGetError() != GL_NO_ERROR) RecordRenderPresentError();
    });
    SubmitRenderingCommand("EndRenderWork", [frameTiming] { EndRenderWork(frameTiming); });
    frameSync_.Sync();
#endif
}

bool FEngineLoop::CaptureFinalFrame(const std::string& path)
{
    if(!engine_ || !engine_->window_) return false;
    glfwSetWindowShouldClose(engine_->window_,GLFW_FALSE);
    auto result=engine_->RequestScreenshot(path);
    finalCapture_=true;
    Tick();
    finalCapture_=false;
    std::string error;
    const bool ok=engine_->FlushScreenshots(result,error);
    if(!ok) std::cerr << "[Screenshot] failed: " << path << " " << error << '\n';
    glfwSetWindowShouldClose(engine_->window_,GLFW_TRUE);
    return ok;
}

bool FEngineLoop::ShouldExit() const
{
    if (!engine_ || !engine_->window_) return true;
    return glfwWindowShouldClose(engine_->window_) != 0;
}

void FEngineLoop::Exit()
{
    if (engine_)
    {
        Engine* engine = engine_;
        engine_ = nullptr;
        FInputState::RemoveUICallbacks(engine->window_);
        engine->Stop();
    }
}

int GuardedMain(Engine& engine, int argc, char** argv)
{
    return GuardedMain(engine, argc, argv, nullptr);
}

int GuardedMain(Engine& engine, int /*argc*/, char** /*argv*/, const char* projectPath)
{
    FEngineLoop loop;
    loop.projectPath_ = projectPath;
    int result = 1;
    try
    {
        result = loop.Init(engine);
        if (result == 0) {
            int frameLimit = 0;
            for (int i=1;i<__argc;++i) {
                const std::string arg(__argv[i]);
                if (arg.rfind("--frames=",0)==0) frameLimit = std::max(0, std::atoi(arg.c_str()+9));
            }
            int frames = 0;
            while (!loop.ShouldExit() && (!frameLimit || frames < frameLimit)) { loop.Tick(); ++frames; }
        }
    }
    catch (const std::exception& error)
    {
        std::cerr << "[Engine] Unhandled exception: " << error.what() << "\n";
        result = 1;
    }
    catch (...)
    {
        std::cerr << "[Engine] Unhandled exception\n";
        result = 1;
    }

    if (result == 0) {
        try {
            for (int i = 1; i < __argc; ++i) {
                const std::string arg(__argv[i]);
                if (arg.rfind("--capture=",0)==0 && !loop.CaptureFinalFrame(arg.substr(10))) result=1;
                else if (arg.rfind("--vk-capture=",0)==0 && !loop.CaptureFinalFrame(arg.substr(13))) result=1;
            }
        } catch (const std::exception& error) {
            std::cerr << "[Screenshot] failed: " << error.what() << '\n'; result=1;
        } catch (...) {
            std::cerr << "[Screenshot] failed: unexpected exception\n"; result=1;
        }
    }
    try { loop.Exit(); }
    catch (const std::exception& error)
    {
        std::cerr << "[Engine] Shutdown exception: " << error.what() << "\n";
        result = 1;
    }
    catch (...)
    {
        std::cerr << "[Engine] Shutdown exception\n";
        result = 1;
    }
    return result;
}
