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
#include "../Core/FFeatureLifecycle.h"
#include "../Render/RenderingThread.h"
#include "../Threading/FTaskGraph.h"

#include <iostream>
#include <exception>
#include <filesystem>
#include <cstdint>
#include <atomic>
#include <algorithm>
#include <cctype>
#include <GL/glew.h>
#include "../RHI/Vulkan/VulkanInclude.h"
#include "../RHI/Vulkan/FVulkanDevice.h"
#include "../RHI/Vulkan/FVulkanShader.h"
#include "../RHI/OpenGL/FOpenGLDevice.h"
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <stdexcept>
#ifndef GAME_BUILD
#include "../Developer/FDeveloperSettings.h"
#endif

#define GLFW_INCLUDE_GLU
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

GLFWwindow* CreateCompatibilityWindow(int major,
                                      int minor,
                                      int width,
                                      int height,
                                      const char* title)
{
    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, major);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, minor);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_COMPAT_PROFILE);
    return glfwCreateWindow(width, height, title, nullptr, nullptr);
}

class FCurrentOpenGLCapabilitySource final : public IGraphicsCapabilitySource
{
public:
    bool QueryIntegerVersion(int& major, int& minor) const override
    {
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        return glGetError() == GL_NO_ERROR && major > 0;
    }

    const char* QueryVersionString() const override
    {
        return reinterpret_cast<const char*>(glGetString(GL_VERSION));
    }

    bool HasExtension(const char* extensionName) const override
    {
        return glewIsSupported(extensionName) == GL_TRUE;
    }

    bool HasRequiredComputeEntryPoints() const override
    {
        static const char* requiredEntryPoints[] = {
            "glDispatchCompute",
            "glMemoryBarrier",
            "glBindBufferBase",
            "glShaderStorageBlockBinding",
            "glBindImageTexture",
        };
        for (const char* entryPoint : requiredEntryPoints)
        {
            if (!glfwGetProcAddress(entryPoint)) return false;
        }
        return true;
    }
};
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
    backendWarnings_.Reset();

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
        rhiBackend_ = ERHIBackend::OpenGL;
    }

    std::cerr << "[RHI] " << FFeatureLifecycleRegistry::Require("rhi.opengl").warning << " (" << rhiReason << ")\n";
    // Prefer a 4.3 compatibility context for the optional Compute backend,
    // then recreate at the supported 3.3 minimum. Compatibility is temporary
    // while the deprecated fixed-function renderers remain available.
    window_ = CreateCompatibilityWindow(4, 3, width_, height_, title);
    if (!window_)
        window_ = CreateCompatibilityWindow(3, 3, width_, height_, title);
    if (!window_)
    {
        std::cerr << "[Engine] Unable to create an OpenGL 4.3 or 3.3 compatibility context; "
                     "this engine requires OpenGL 3.3 or newer.\n";
        cleanupGraphics();
        return false;
    }
    glfwMakeContextCurrent(window_);

    glewExperimental = GL_TRUE;
    const GLenum glewStatus = glewInit();
    glGetError(); // GLEW may leave one benign GL_INVALID_ENUM on core-capable drivers.
    if (glewStatus != GLEW_OK)
    {
        std::cerr << "[Engine] GLEW initialization failed: "
                  << reinterpret_cast<const char*>(glewGetErrorString(glewStatus)) << "\n";
        cleanupGraphics();
        return false;
    }

    const FCurrentOpenGLCapabilitySource capabilitySource;
    graphicsCapabilities_ = ProbeGraphicsCapabilities(capabilitySource);
    if (!graphicsCapabilities_.MeetsOpenGL33())
    {
        std::cerr << "[Engine] Detected OpenGL " << graphicsCapabilities_.major << "."
                  << graphicsCapabilities_.minor
                  << "; this engine requires OpenGL 3.3 or newer.\n";
        cleanupGraphics();
        return false;
    }
    contextGeneration_ = NextContextGeneration();
    SetActiveRenderTargetContextGeneration(contextGeneration_);
    backendSelection_ = SelectRayTracingBackend(
        proj_.defaultRenderFeatures.rayTracingBackend, graphicsCapabilities_);
    std::cout << "[Engine] OpenGL " << graphicsCapabilities_.major << "."
              << graphicsCapabilities_.minor << " initialized\n";
    std::cout << "[RHI] effective OpenGL\n";

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread", 1, "Render thread mode");
    FTaskGraph::Get().Startup(0);

    // member resize callback via user-pointer trampoline (no global state)
    glfwSetWindowUserPointer(window_, this);
    glfwSetFramebufferSizeCallback(window_, &Engine::resizeTrampoline);
    return true;
}

void Engine::cleanupGraphics()
{
    FlushRenderingCommands();
    if (screenshotDevice_) {
        SubmitRenderingCommand("CleanupScreenshots", [this] { screenshotDevice_.reset(); });
    }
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
    ResolveRayTracingBackend(proj_.defaultRenderFeatures.rayTracingBackend);
}

const FBackendSelection& Engine::ResolveRayTracingBackend(ERayTracingBackend requested)
{
    FBackendSelection next;
    if (rhiBackend_ == ERHIBackend::Vulkan) {
        next.requested=requested;
        if (requested == ERayTracingBackend::CompatibleGL33) {
            next.selected=ERayTracingBackend::CompatibleGL33;
            next.fallbackReason="Compatible ray effects are unavailable on Vulkan";
        } else {
            next.selected=ERayTracingBackend::ComputeGL43;
            next.available=next.rayTracingEnabled=true;
        }
    } else {
        next=SelectRayTracingBackend(requested, graphicsCapabilities_);
    }
    const bool changed = next.requested != backendSelection_.requested ||
        next.selected != backendSelection_.selected ||
        next.available != backendSelection_.available ||
        next.rayTracingEnabled != backendSelection_.rayTracingEnabled ||
        next.fallbackReason != backendSelection_.fallbackReason;
    backendSelection_ = next;

    if (changed)
    {
        std::cout << "[Engine] ray backend requested="
                  << FProjectDescriptor::RayTracingBackendName(backendSelection_.requested)
                  << " selected="
                  << FProjectDescriptor::RayTracingBackendName(backendSelection_.selected)
                  << " available=" << (backendSelection_.available ? "yes" : "no") << "\n";
    }

    if (backendWarnings_.ShouldEmit(backendSelection_))
    {
        std::cerr << "[Engine] warning: " << backendSelection_.fallbackReason << "\n";
    }
    return backendSelection_;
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
    SubmitRenderingCommand("ResizeViewport", [w, h] { glViewport(0, 0, w, h); });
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
        if (role_ == Role::Editor || (role_ == Role::Game && DrawsVulkanScene())) Render();
        return;
    }
    TickEditorObjects(dt);
    subsystems_.TickAll(dt);
    if (UWorld* world = TickWorld()) world->Tick(dt);
    if (UWorld* world = EndOfFrameUpdateWorld()) world->SendAllEndOfFrameUpdates();
    Render();
    subsystems_.Get<UAudioSubsystem>()->Update(dt);
}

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
                      << " backend=" << FProjectDescriptor::RayTracingBackendName(proj_.defaultRenderFeatures.rayTracingBackend)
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
            throw std::runtime_error("Vulkan initialization failed: " + error);
        }
        contextGeneration_=vulkanDevice_->ContextGeneration();
        startupBegun_=true; OnStartup();
        BootWorld(projPath ? std::filesystem::absolute(projPath).parent_path().string() : std::filesystem::current_path().string());
        return;
    }
    const auto* renderThread = FConsoleManager::Get().FindConsoleVariable("r.RenderThread");
    const auto mode = renderThread && renderThread->GetInt() ? ERenderThreadMode::On : ERenderThreadMode::Off;
    GLFWwindow* const renderWindow = window_;
    StartRenderingThread(mode, [renderWindow] { glfwMakeContextCurrent(renderWindow); });
    resolveRayTracingBackend();

    startupBegun_ = true;
    OnStartup();
    handleResize(width_, height_);          // initial viewport / ortho

    BootWorld(projPath ? std::filesystem::absolute(projPath).parent_path().string()
                      : std::filesystem::current_path().string());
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
        if(vulkanDevice_) vulkanDevice_->FlushReadbacks();
        if(screenshotDevice_) { screenshotDevice_->FlushReadbacks(); screenshotDevice_.reset(); }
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
        if(!vulkanDevice_ && !screenshotDevice_) screenshotDevice_=std::make_unique<FOpenGLDevice>(contextGeneration_);
        FRHIDevice* device=vulkanDevice_ ? static_cast<FRHIDevice*>(vulkanDevice_.get()) : screenshotDevice_.get();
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
    SubmitRenderingCommand("FlushScreenshots",[this] { if(vulkanDevice_) vulkanDevice_->FlushReadbacks(); if(screenshotDevice_) screenshotDevice_->FlushReadbacks(); });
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
    subsystems_.InitAll();
    if (role_ == Role::Game && world_) { AttachRenderScene(world_); world_->SetScriptSubsystem(scripts); world_->BeginPlay(); }

}
