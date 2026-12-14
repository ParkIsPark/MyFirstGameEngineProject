#include "Engine.h"
#include "FEngineLoop.h"
#include "UAudioSubsystem.h"
#include "FConsoleManager.h"
#include "UWorld.h"
#include "../Render/FScene.h"
#include "FWorldSerializer.h"
#include "../Script/UScriptSubsystem.h"
#include "FRenderTarget.h"
#include "FIniFile.h"
#include <fstream>
#include "../Core/FFeatureLifecycle.h"
#include "../Render/RenderingThread.h"
#include "../Threading/FTaskGraph.h"

#include <iostream>
#include <exception>
#include <filesystem>
#include <cstdint>
#include <atomic>
#include <algorithm>
#include <vector>
#include <cctype>
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include "../Render/OpenGL/FOpenGLContext.h"
#include <GL/glew.h>
#endif
#include "../RHI/Vulkan/VulkanInclude.h"
#include "../RHI/Vulkan/FVulkanDevice.h"
#include "../RHI/Vulkan/FVulkanShader.h"
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include "../RHI/OpenGL/FOpenGLDevice.h"
#endif
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <stdexcept>
#ifndef GAME_BUILD
#include "../Developer/FDeveloperSettings.h"
#endif

#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#define GLFW_INCLUDE_GLU
#else
#define GLFW_INCLUDE_NONE
#endif
#define GLFW_DLL
#include <GLFW/glfw3.h>

namespace
{
std::uint64_t NextContextGeneration()
{
    static std::uint64_t generation = 0;
    ++generation;
    if (generation == 0) ++generation;
    return generation;
}

} // namespace

ERHIBackend ResolveRHIBackend(int argc, char** argv, bool bEditor, std::string& outReason)
{
    const char* selected = nullptr;
    for (int i = 1; i < argc; ++i)
        if (argv[i] && std::string(argv[i]).rfind("--rhi=", 0) == 0) selected = argv[i] + 6;
    if (selected) {
        const std::string value(selected);
        std::string normalized = value;
        std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (normalized == "gl" || normalized == "opengl") { outReason = "command line: OpenGL"; return ERHIBackend::OpenGL; }
        if (normalized == "vulkan") { outReason = "command line: Vulkan"; return ERHIBackend::Vulkan; }
        outReason = "invalid command-line RHI; using Vulkan";
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true)) std::cerr << "[RHI] Unknown backend '" << value << "'; using Vulkan.\n";
        return ERHIBackend::Vulkan;
    }
#ifndef GAME_BUILD
    if (bEditor && std::filesystem::exists("Config/DeveloperSettings.ini")) {
        const auto settings = FDeveloperSettings::Load("Config/DeveloperSettings.ini");
        outReason = "Editor Developer Settings";
        return settings.rhi;
    }
#else
    (void)bEditor;
#endif
    outReason = "default: Vulkan";
    return ERHIBackend::Vulkan;
}

Engine::Engine(Role role) : role_(role), vulkanInitResult_(EVulkanInitResult::Failed)
{
    subsystems_.Register(new UScriptSubsystem());
    subsystems_.Register(new UAudioSubsystem());
}

Engine::~Engine()
{
    FlushRenderingCommands();
    StopRenderingThread();
    DetachRenderScene();
    delete world_;
    FTaskGraph::Get().Shutdown();
    cleanupGraphics();
}

void Engine::AttachRenderScene(UWorld* world)
{
    if (renderSceneWorld_ == world) return;
    DetachRenderScene();
    if (!world) return;
    renderScene_ = std::make_unique<FScene>();
    renderSceneWorld_ = world;
    world->SetRenderScene(renderScene_.get());
}
void Engine::DetachRenderScene()
{
    if (renderSceneWorld_) renderSceneWorld_->SetRenderScene(nullptr);
    renderSceneWorld_ = nullptr;
    renderScene_.reset();
}

bool Engine::Init(int width, int height, const char* title)
{
    width_  = width;
    height_ = height;
    initialWindowTitle_ = title ? title : "Engine";
    if (!forceOpenGL_) vulkanInitResult_ = EVulkanInitResult::Failed;

    cleanupGraphics();

    if (!glfwInit())
    {
        std::cerr << "[Engine] GLFW initialization failed\n";
        return false;
    }
    glfwInitialized_ = true;

    std::string rhiReason;
    if (forceOpenGL_)
        rhiReason = vulkanInitResult_ == EVulkanInitResult::RequestedDeviceNotFound
            ? "Vulkan fallback: requested device not found" : "Vulkan fallback: unavailable";
    rhiBackend_ = forceOpenGL_ ? ERHIBackend::OpenGL : ResolveRHIBackend(__argc, __argv, role_ == Role::Editor, rhiReason);
#if defined(ENGINE_WITH_GL) && !ENGINE_WITH_GL
    if (rhiBackend_ == ERHIBackend::OpenGL) {
        std::cerr << "[RHI] OpenGL RHI not built (EngineWithGL=false) (" << rhiReason << ")\n";
        rhiBackend_ = ERHIBackend::Vulkan;
    }
#endif
    std::cout << "[RHI] requested " << (rhiBackend_ == ERHIBackend::Vulkan ? "Vulkan" : "OpenGL")
              << " (" << rhiReason << ")\n";
    if (rhiBackend_ == ERHIBackend::Vulkan) {
        const bool forcedUnavailable = std::any_of(__argv + 1, __argv + __argc, [](const char* arg) { return std::string(arg) == "--vulkan-force-unavailable"; });
        if (forcedUnavailable) {
            vulkanInitResult_ = EVulkanInitResult::Unavailable;
            rhiReason = "Vulkan fallback: forced unavailable";
        } else if (!glfwVulkanSupported()) {
            vulkanInitResult_ = EVulkanInitResult::Unavailable;
            rhiReason = "Vulkan fallback: GLFW loader unavailable";
        } else if (volkInitialize() != VK_SUCCESS) {
            vulkanInitResult_ = EVulkanInitResult::Unavailable;
            rhiReason = "Vulkan fallback: volk initialization failed";
        } else {
            volkInitialized_ = true;
            FVulkanShaderModuleSet shader; std::string shaderError;
            if (!LoadVulkanShader("TestCube", 0, shader, shaderError) || !LoadVulkanShader("TestCube", 1, shader, shaderError)) {
                std::cerr << "[RHI] " << shaderError << "\n"; cleanupGraphics(); return false;
            }
            glfwDefaultWindowHints();
            glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
            window_ = glfwCreateWindow(width_, height_, title, nullptr, nullptr);
            if (window_) {
                std::cout << "[RHI] effective Vulkan\n";
                FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread", 1, "Render thread mode");
                auto* deviceSetting=FConsoleManager::Get().RegisterConsoleVariable("r.Vulkan.Device", "", "Vulkan device name substring");
                for (int i=1; i<__argc; ++i) {
                    const std::string arg(__argv[i]);
                    if (arg.rfind("--device=",0)==0) deviceSetting->Set(arg.substr(9).c_str());
                }
                FTaskGraph::Get().Startup(0);
                glfwSetWindowUserPointer(window_, this);
                glfwSetFramebufferSizeCallback(window_, &Engine::resizeTrampoline);
                return true;
            }
            std::cerr << "[RHI] Vulkan window creation failed.\n";
            cleanupGraphics(); return false;
        }
#if defined(ENGINE_WITH_GL) && !ENGINE_WITH_GL
        std::cerr << "[RHI] " << rhiReason << " (OpenGL RHI not built)\n";
        cleanupGraphics(); return false;
#else
        rhiBackend_ = ERHIBackend::OpenGL;
#endif
    }

#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
    std::cerr << "[RHI] " << FFeatureLifecycleRegistry::Require("rhi.opengl").warning << " (" << rhiReason << ")\n";
    if (!InitializeOpenGLContext(width_, height_, title, window_, graphicsCapabilities_)) {
        cleanupGraphics(); return false;
    }
    contextGeneration_ = NextContextGeneration();
    SetActiveRenderTargetContextGeneration(contextGeneration_);
    std::cout << "[Engine] OpenGL " << graphicsCapabilities_.major << "."
              << graphicsCapabilities_.minor << " initialized\n";
    std::cout << "[RHI] effective OpenGL\n";
    resolveRayTracingBackend();

    FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread", 1, "Render thread mode");
    FTaskGraph::Get().Startup(0);

    // member resize callback via user-pointer trampoline (no global state)
    glfwSetWindowUserPointer(window_, this);
    glfwSetFramebufferSizeCallback(window_, &Engine::resizeTrampoline);
    return true;
#else
    cleanupGraphics(); return false;
#endif
}

void Engine::cleanupGraphics()
{
    FlushRenderingCommands();
    if (widgetRenderer_) SubmitRenderingCommand("CleanupWidgets", [this] { widgetRenderer_.reset(); });
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
    if (screenshotDevice_) {
        SubmitRenderingCommand("CleanupScreenshots", [this] { screenshotDevice_.reset(); });
    }
#endif
    FlushRenderingCommands();
    StopRenderingThread();
    if (vulkanDevice_) { vulkanDevice_->Shutdown(); vulkanDevice_.reset(); }
    SetActiveRenderTargetContextGeneration(0);
    if (window_)
    {
        glfwDestroyWindow(window_);
        window_ = nullptr;
    }
    if (glfwInitialized_)
    {
        glfwTerminate();
        glfwInitialized_ = false;
    }
    if (volkInitialized_) { volkFinalize(); volkInitialized_ = false; }
    graphicsCapabilities_ = FGraphicsCapabilities{};
    backendSelection_ = FBackendSelection{};
    contextGeneration_ = 0;
}

void Engine::resolveRayTracingBackend()
{
    backendSelection_ = SelectRayBackend(rhiBackend_, graphicsCapabilities_);
    std::cout << "[Engine] ray backend: " << RayBackendName(backendSelection_.selected) << '\n';
}

bool Engine::KeyDown(int glfwKey) const
{
    return window_ && glfwGetKey(window_, glfwKey) == GLFW_PRESS;
}

void Engine::resizeTrampoline(GLFWwindow* win, int w, int h)
{
    static_cast<Engine*>(glfwGetWindowUserPointer(win))->handleResize(w, h);
}

void Engine::handleResize(int w, int h)
{
    FlushRenderingCommands();
    width_  = w;
    height_ = h;
    if (rhiBackend_ == ERHIBackend::Vulkan) {
        if (vulkanDevice_) SubmitRenderingCommand("VulkanResize", [this, w, h] { vulkanDevice_->RequestResize(w, h); });
        return;
    }
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
    SubmitRenderingCommand("ResizeViewport", [w, h] { glViewport(0, 0, w, h); });
#endif
    OnResize(w, h);
}

void Engine::Tick(float dt)
{
    FConsoleManager::Get().CallAllConsoleVariableSinks();
    if (rhiBackend_ == ERHIBackend::Vulkan) {
        if (role_ == Role::Editor) TickEditorObjects(dt);
        subsystems_.TickAll(dt);
        if (UWorld* world = TickWorld()) world->Tick(dt);
        if (UWorld* world = EndOfFrameUpdateWorld()) world->SendAllEndOfFrameUpdates();
        if (role_ == Role::Game && widgetApp_.HasRoots()) {
            int w=0,h=0; glfwGetWindowSize(window_, &w, &h); widgetApp_.SetViewportRect({0,0},{(float)w,(float)h});
        }
        if (role_ == Role::Game || TickWorld()) widgetApp_.Tick();
        if (role_ == Role::Editor || (role_ == Role::Game && DrawsVulkanScene())) Render();
        return;
    }
    TickEditorObjects(dt);
    subsystems_.TickAll(dt);
    if (UWorld* world = TickWorld()) world->Tick(dt);
    if (UWorld* world = EndOfFrameUpdateWorld()) world->SendAllEndOfFrameUpdates();
    if (role_ == Role::Game && widgetApp_.HasRoots()) {
        int w=0,h=0; glfwGetWindowSize(window_, &w, &h); widgetApp_.SetViewportRect({0,0},{(float)w,(float)h});
    }
    if (role_ == Role::Game || TickWorld()) widgetApp_.Tick();
    Render();
    subsystems_.Get<UAudioSubsystem>()->Update(dt);
}

bool Engine::SwitchRequestedLevel(UWorld*& world, EWorldKind kind)
{
    if (!world) return false;
    const auto path=world->TakeLuaLevel(); if (path.empty()) return false;
    std::unique_ptr<UWorld> next;
    try { next.reset(FWorldSerializer::LoadFromFile(path.string().c_str(),proj_.defaultRenderFeatures)); }
    catch (const std::exception& error) { std::cerr << "[Game] Level load failed: " << error.what() << '\n'; return false; }
    if (!next) { std::cerr << "[Game] Level load failed: " << path.string() << '\n'; return false; }
    FlushRenderingCommands(); world->EndPlay(); DetachRenderScene(); delete world; world=nullptr;
    world=next.release(); world->SetScriptSubsystem(subsystems_.Get<UScriptSubsystem>());
    world->SetAudioSubsystem(subsystems_.Get<UAudioSubsystem>()); world->SetWidgetApp(&WidgetApp());
    AttachRenderScene(world); world->InitializeSubsystems(kind); world->BeginPlay();
    return true;
}
void Engine::ProcessRequestedLevel() { if (role_==Role::Game) SwitchRequestedLevel(world_,EWorldKind::Game); }

int Engine::Run(const char* projPath)
{
    return GuardedMain(*this, 0, nullptr, projPath);
}

void Engine::Start(const char* projPath)
{
    // Two-stage data-driven boot (P7): the .proj manifest (ProjectName/Engine
    // Version) + the project's Setting/DefaultEngine.ini ([Display]/[Render]/
    // [Startup]); fall back to a legacy flat .proj. Missing/garbage -> defaults
    // (never crash). Window size/title applied only when something loaded, so the
    // no-project demo path keeps the size passed to Init().
    std::string projDir;
    if (projPath)
    {
        namespace fs = std::filesystem;
        proj_.LoadProject(projPath);                       // identity (manifest)
        projDir = fs::path(projPath).parent_path().string();
        FIniFile renderIni;
        const auto renderPath = fs::path(projDir) / "Setting/DefaultEngine.ini";
        if (renderIni.LoadFromFile(renderPath.string().c_str())) {
            auto* cvar=FConsoleManager::Get().FindConsoleVariable("r.RenderThread");
            if(cvar) cvar->Set(renderIni.GetInt("Render","RenderThread",1) ? "1" : "0");
        }

        const std::string settingIni =
            (fs::path(projDir) / "Setting" / "DefaultEngine.ini").string();
        bool loaded = proj_.LoadSettings(settingIni.c_str());
        if (!loaded) loaded = proj_.LoadFromFile(projPath);   // legacy flat .proj

        if (loaded)
        {
            glfwSetWindowSize(window_, proj_.width, proj_.height);
            glfwSetWindowTitle(window_, proj_.windowTitle.c_str());
            handleResize(proj_.width, proj_.height);
            std::cout << "[Engine] project '" << proj_.projectName << "' / '"
                      << proj_.windowTitle << "' " << proj_.width << "x" << proj_.height
                      << " hardwareRaster=on"
                      << " rayTracing=" << (proj_.defaultRenderFeatures.rayTracing ? "on" : "off")
                      << " shadows=" << (proj_.defaultRenderFeatures.rayTracedShadows ? "on" : "off")
                      << " gi=" << (proj_.defaultRenderFeatures.rayTracedGI ? "on" : "off")
                      << " reflections=" << (proj_.defaultRenderFeatures.rayTracedReflections ? "on" : "off")
                      << " startup=" << (proj_.startupWorld.empty() ? "(none)" : proj_.startupWorld)
                      << "\n";
        }
        else std::cout << "[Engine] project load failed -> defaults\n";
    }


    if (rhiBackend_ == ERHIBackend::Vulkan) {
        int framebufferWidth = 0, framebufferHeight = 0;
        glfwGetFramebufferSize(window_, &framebufferWidth, &framebufferHeight);
        if (framebufferWidth > 0 && framebufferHeight > 0) { width_ = framebufferWidth; height_ = framebufferHeight; }
        const auto* thread = FConsoleManager::Get().FindConsoleVariable("r.RenderThread");
        StartRenderingThread(thread && thread->GetInt() ? ERenderThreadMode::On : ERenderThreadMode::Off, {});
        vulkanDevice_ = std::make_unique<FVulkanDevice>();
        EVulkanInitResult initialized = EVulkanInitResult::Failed; std::string error;
        SubmitRenderingCommand("VulkanInit", [this, &initialized, &error, framebufferWidth, framebufferHeight] {
#ifdef _DEBUG
            constexpr bool validation = true;
#else
            constexpr bool validation = false;
#endif
            initialized = vulkanDevice_->Initialize(window_, validation, error);
            if (initialized == EVulkanInitResult::Ok) vulkanDevice_->RequestResize(framebufferWidth, framebufferHeight);
        });
        FlushRenderingCommands();
        vulkanInitResult_ = initialized;
        if (initialized != EVulkanInitResult::Ok) {
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
            if (initialized == EVulkanInitResult::Unavailable || initialized == EVulkanInitResult::RequestedDeviceNotFound) {
                std::cerr << "[Vulkan] " << error << "; falling back to OpenGL.\n";
                SubmitRenderingCommand("VulkanFallbackShutdown", [this] { vulkanDevice_->Shutdown(); });
                FlushRenderingCommands(); StopRenderingThread(); vulkanDevice_.reset();
                const int oldWidth=width_, oldHeight=height_;
                const std::string title=projPath ? proj_.windowTitle : initialWindowTitle_;
                forceOpenGL_=true;
                const bool ok=Init(oldWidth,oldHeight,title.c_str());
                forceOpenGL_=false;
                if (!ok) throw std::runtime_error("OpenGL fallback initialization failed");
                vulkanInitResult_=initialized; Start(projPath); return;
            }
#endif
            throw std::runtime_error("Vulkan initialization failed: " + error);
        }
        contextGeneration_=vulkanDevice_->ContextGeneration();
        resolveRayTracingBackend();
        startupBegun_=true; OnStartup();
        BootWorld(projPath ? std::filesystem::absolute(projPath).parent_path().string() : std::filesystem::current_path().string());
        return;
    }
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
    const auto* renderThread = FConsoleManager::Get().FindConsoleVariable("r.RenderThread");
    const auto mode = renderThread && renderThread->GetInt() ? ERenderThreadMode::On : ERenderThreadMode::Off;
    GLFWwindow* const renderWindow = window_;
    StartRenderingThread(mode, [renderWindow] { glfwMakeContextCurrent(renderWindow); });

    startupBegun_ = true;
    OnStartup();
    handleResize(width_, height_);          // initial viewport / ortho

    BootWorld(projPath ? std::filesystem::absolute(projPath).parent_path().string()
                      : std::filesystem::current_path().string());
#else
    throw std::runtime_error("OpenGL RHI not built (EngineWithGL=false)");
#endif
}

void Engine::Stop()
{
    FlushRenderingCommands();
    std::exception_ptr firstError;
    bool worldEnded=false;
    if (vulkanDevice_ && world_) { world_->EndPlay(); worldEnded=true; }
    if (vulkanDevice_ && startupBegun_) {
        startupBegun_=false;
        try { OnShutdown(); } catch (...) { firstError=std::current_exception(); }
    }
    SubmitRenderingCommand("FinishScreenshots", [this] {
        widgetRenderer_.reset();
        if(vulkanDevice_) vulkanDevice_->FlushReadbacks();
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
        if(screenshotDevice_) { screenshotDevice_->FlushReadbacks(); screenshotDevice_.reset(); }
#endif
        if(vulkanDevice_) { vulkanDevice_->Shutdown(); vulkanValidationMessages_=vulkanDevice_->ValidationMessageCount(); }
    });
    FlushRenderingCommands();
    StopRenderingThread();
    if (vulkanDevice_) {
        vulkanDevice_.reset();
    }
    if (world_ && !worldEnded) world_->EndPlay();
    if (startupBegun_)
    {
        startupBegun_ = false;
        try { OnShutdown(); }
        catch (...) { firstError = std::current_exception(); }
    }
    try { subsystems_.ShutdownAll(); }
    catch (...) { if (!firstError) firstError = std::current_exception(); }
    DetachRenderScene();
    delete world_;
    world_ = nullptr;
    if (firstError) std::rethrow_exception(firstError);
}

std::shared_ptr<Engine::FScreenshotResult> Engine::RequestScreenshot(const std::string& path) {
    auto status=std::make_shared<FScreenshotResult>();
    try {
        const std::filesystem::path output(path);
        std::error_code error;
        const bool exists=std::filesystem::exists(output,error);
        if(error) throw std::filesystem::filesystem_error("cannot inspect capture",output,error);
        if(exists) {
            const bool regular=std::filesystem::is_regular_file(output,error);
            if(error) throw std::filesystem::filesystem_error("cannot inspect capture",output,error);
            if(!regular) throw std::runtime_error("capture path is not a regular file");
            std::filesystem::remove(output,error);
            if(error) throw std::filesystem::filesystem_error("cannot remove existing capture",output,error);
        }
    } catch(const std::exception& error) {
        status->complete=true; status->error=error.what();
        std::cerr << "[Screenshot] failed: " << path << " " << status->error << '\n';
        return status;
    }
    SubmitRenderingCommand("RequestScreenshot",[this,path,status] {
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
        if(!vulkanDevice_ && !screenshotDevice_) screenshotDevice_=std::make_unique<FOpenGLDevice>(contextGeneration_);
        FRHIDevice* device=vulkanDevice_ ? static_cast<FRHIDevice*>(vulkanDevice_.get()) : screenshotDevice_.get();
#else
        FRHIDevice* device=vulkanDevice_.get();
#endif
        device->RequestBackbufferReadback([path,status](FRHIReadbackResult&& result) {
            status->ok=result.ok && stbi_write_png(path.c_str(),static_cast<int>(result.width),static_cast<int>(result.height),4,result.bytes.data(),static_cast<int>(result.width*4));
            status->error=status->ok ? "" : (result.ok ? "PNG encoding failed" : result.error);
            status->complete=true;
            if(!status->ok) std::cerr << "[Screenshot] failed: " << path << " " << status->error << '\n';
            else std::cout << "[Screenshot] saved: " << path << '\n';
        });
    });
    return status;
}
bool Engine::FlushScreenshots(const std::shared_ptr<FScreenshotResult>& result, std::string& error) {
    SubmitRenderingCommand("FlushScreenshots",[this] { if(vulkanDevice_) vulkanDevice_->FlushReadbacks();
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
        if(screenshotDevice_) screenshotDevice_->FlushReadbacks();
#endif
    });
    FlushRenderingCommands();
    if(!result || !result->complete) { error="backbuffer was not presented"; return false; }
    error=result->error; return result->ok;
}
std::uint32_t Engine::VulkanValidationMessageCount() const {
    if (!vulkanDevice_) return vulkanValidationMessages_;
    FlushRenderingCommands(); return vulkanDevice_->ValidationMessageCount();
}
std::uint32_t Engine::VulkanMinimizedFrameCount() const {
    if (!vulkanDevice_) return 0;
    FlushRenderingCommands(); return vulkanDevice_->MinimizedFrameCount();
}

void Engine::BootWorld(const std::string& projectRoot)
{
    if (role_ == Role::Game) world_ = WorldSetting();

    // Data-driven startup world: if the app didn't build one in code and the
    // settings name a StartupWorld, load Content/<StartupWorld>.world.
    if (role_ == Role::Game && !world_ && !proj_.startupWorld.empty())
    {
        namespace fs = std::filesystem;
        const std::string wp =
            (fs::path(projectRoot) / "Content" / (proj_.startupWorld + ".world")).string();
        world_ = FWorldSerializer::LoadFromFile(wp.c_str(), proj_.defaultRenderFeatures);
        std::cout << "[Engine] startup world '" << wp << "' "
                  << (world_ ? "loaded" : "not found") << "\n";
    }
    auto* scripts = subsystems_.Get<UScriptSubsystem>();
    scripts->SetProjectRoot(projectRoot);
    auto* audio = subsystems_.Get<UAudioSubsystem>();
    audio->SetProjectRoot(projectRoot);
    bool headless = false;
    for (int i=1; i<__argc; ++i) if (std::string_view(__argv[i]) == "--headless") headless = true;
    audio->SetHeadless(headless);
    subsystems_.InitAll();
    if (role_ == Role::Game && world_) { AttachRenderScene(world_); world_->SetScriptSubsystem(scripts); world_->SetAudioSubsystem(subsystems_.Get<UAudioSubsystem>()); world_->SetWidgetApp(&WidgetApp()); world_->InitializeSubsystems(EWorldKind::Game); world_->BeginPlay(); }

}
#ifndef GAME_BUILD
#include "../Editor/EditorEngine.h"
#include "FGameModuleHost.h"
#include "../Serialization/FArchive.h"
#include "../Core/Reflection/FClassInfo.h"
#include "../World/AActor.h"
#include <memory>
extern "C" ENGINE_API int RunEditor(int argc, char** argv, const char* projectDir)
{
    namespace fs = std::filesystem;
    const fs::path root = fs::absolute(projectDir);
    FIniFile projectConfig;
    const fs::path configPath = root / "Project.ini";
    std::string name;
    if (projectConfig.LoadFromFile(configPath.string().c_str())) {
        name = projectConfig.GetString("Project", "Name", "");
    } else {
        std::error_code scanError;
        if (fs::exists(configPath, scanError) || scanError) {
            std::cerr << "[GameModule] Cannot read existing Project.ini\n"; return 1;
        }
        std::vector<fs::path> manifests;
        for (fs::directory_iterator it(root, scanError), end; !scanError && it != end; it.increment(scanError))
            if (it->is_regular_file(scanError) && it->path().extension() == ".proj") manifests.push_back(it->path());
        if (!scanError && manifests.size() == 1) {
            FIniFile manifest;
            if (manifest.LoadFromFile(manifests[0].string().c_str())) name = manifest.GetString("", "ProjectName", "");
        }
        if (name.empty() && argc > 0 && argv && argv[0]) {
            const auto stem = fs::path(argv[0]).stem().string();
            if (stem.size() > 7 && stem.compare(stem.size() - 7, 7, "-Editor") == 0) name = stem.substr(0, stem.size() - 7);
        }
        if (!name.empty() && name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos) {
            std::cerr << "[GameModule] Project.ini missing; migrating project identity from manifest or launcher\n";
            std::ofstream config(configPath, std::ios::out | std::ios::trunc);
            if (config) config << "[Project]\nName = " << name << "\n";
            else std::cerr << "[GameModule] Could not write Project.ini\n";
        }
    }
    if (name.empty() || name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) {
        std::cerr << "[GameModule] Invalid project name in Project.ini\n"; return 1;
    }
    std::error_code ec;
    fs::current_path(root, ec);
    if (ec) { std::cerr << "[GameModule] Cannot enter project directory\n"; return 1; }
    const fs::path hot = root / "bin" / "HotReload";
    if (fs::is_directory(hot, ec)) {
        std::vector<fs::path> copies;
        for (fs::directory_iterator it(hot, ec), end; !ec && it != end; it.increment(ec)) {
            const auto& entry = *it;
            const auto file = entry.path().filename().string();
            if (file.rfind(name + "-", 0) == 0 && !entry.is_symlink(ec) && entry.is_regular_file(ec))
                copies.push_back(entry.path());
        }
        for (const auto& copy : copies) if (copy.extension() == ".dll") {
            // Do not remove the PDB of a copy still loaded by another editor.
            std::error_code ignored;
            if (fs::remove(copy, ignored) && !ignored) {
                auto pdb = copy; pdb.replace_extension(".pdb");
                fs::remove(pdb, ignored);
            }
        }
        for (const auto& copy : copies) if (copy.extension() == ".pdb") {
            auto dll = copy; dll.replace_extension(".dll");
            std::error_code ignored;
            if (!fs::exists(dll, ignored) && !ignored) fs::remove(copy, ignored);
        }
        // New copies live in numeric directories so their PDB keeps the build name.
        ec.clear();
        for (fs::directory_iterator it(hot, ec), end; !ec && it != end; it.increment(ec)) {
            const auto& entry = *it;
            const auto directory = entry.path().filename().string();
            if (directory.empty() || !std::all_of(directory.begin(), directory.end(), [](unsigned char c) { return std::isdigit(c) != 0; }) ||
                entry.is_symlink(ec) || !entry.is_directory(ec)) continue;
            const auto dll = entry.path() / (name + ".dll");
            std::error_code ignored;
            const bool exists = fs::exists(dll, ignored);
            if (!ignored && (!exists || (fs::remove(dll, ignored) && !ignored))) {
                fs::remove(entry.path() / (name + ".pdb"), ignored);
                fs::remove(entry.path(), ignored);
            }
        }
    }
    FGameModuleHost host;
    if (!host.Load(root / "bin" / (name + ".dll")))
        std::cerr << "[GameModule] Failed to load game module (" << host.LastError() << "); unknown types will be preserved\n";
    bool place = false; std::string save, roundtrip;
    for (int i=1;i<argc;++i) {
        const std::string arg(argv[i]);
        if (arg == "--auto-place-sample") place = true;
        if (arg.rfind("--save=",0) == 0) save = arg.substr(7);
        if (arg.rfind("--roundtrip=",0) == 0) roundtrip = arg.substr(12);
    }
    if (!roundtrip.empty() && !save.empty()) {
        std::unique_ptr<UWorld> world(FWorldSerializer::LoadFromFile(roundtrip.c_str()));
        const auto* info = FindClassInfo("RotatingCube", EClassKind::Actor);
        bool found = false;
        if (world && info && info->fromActor) for (auto* actor : world->GetScene().Actors)
            if (std::string(actor->TypeName()) == "RotatingCube" && info->fromActor(actor)) found = true;
        if (!found) { std::cerr << "[GameModule] Sample type did not round-trip\n"; return 1; }
        std::cout << "[GameModule] Sample type round-trip verified\n";
        return FWorldSerializer::SaveToFile(*world, save.c_str()) ? 0 : 1;
    }
    if (place && !save.empty()) {
        std::unique_ptr<UWorld> world(FWorldSerializer::LoadFromFile((root / "Content/DefaultWorld.world").string().c_str()));
        if (!world) world = std::make_unique<UWorld>();
        auto* actor = FActorFactory::Create("RotatingCube");
        if (!actor) return 1;
        actor->name = "SampleRotator";
        actor->SetActorLocation({2.f, 1.f, 0.f});
        world->Spawn(actor);
        return FWorldSerializer::SaveToFile(*world, save.c_str()) ? 0 : 1;
    }
    EditorEngine editor;
    editor.ConfigureGameModule(host);
    const std::string title = name + " Editor";
    if (!editor.Init(1280, 800, title.c_str())) return 1;
    const auto manifest = (root / (name + ".proj")).string();
    return GuardedMain(editor, argc, argv, manifest.c_str());
}
#endif
