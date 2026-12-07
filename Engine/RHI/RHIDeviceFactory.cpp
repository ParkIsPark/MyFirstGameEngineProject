#include "RHIDeviceFactory.h"
#include "FRHIDevice.h"
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include "FOpenGLDevice.h"
#endif
#include "FRenderTarget.h"
std::unique_ptr<FRHIDevice> CreateRHIDevice(ERHIBackend backend, std::uint64_t generation, std::string& error) {
    if (backend != ERHIBackend::OpenGL) { error="Vulkan device is owned by Engine and passed to the scene renderer"; return {}; }
    if (!generation || generation!=ActiveRenderTargetContextGeneration()) { error="invalid context generation"; return {}; }
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
    error.clear(); return std::make_unique<FOpenGLDevice>(generation);
#else
    error="OpenGL RHI not built (EngineWithGL=false)"; return {};
#endif
}
