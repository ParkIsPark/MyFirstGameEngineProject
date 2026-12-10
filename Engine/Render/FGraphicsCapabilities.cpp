#include "FGraphicsCapabilities.h"

#include <cerrno>
#include <cctype>
#include <cstdlib>
#include <limits>

#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
namespace
{
bool VersionAtLeast(int major, int minor, int requiredMajor, int requiredMinor)
{
    return major > requiredMajor || (major == requiredMajor && minor >= requiredMinor);
}

bool ParseVersion(const char* text, int& major, int& minor)
{
    if (!text) return false;

    while (*text && !std::isdigit(static_cast<unsigned char>(*text))) ++text;
    if (!*text) return false;

    errno = 0;
    char* end = nullptr;
    const long parsedMajor = std::strtol(text, &end, 10);
    if (end == text || *end != '.' || errno == ERANGE
        || parsedMajor > std::numeric_limits<int>::max()) return false;

    text = end + 1;
    errno = 0;
    const long parsedMinor = std::strtol(text, &end, 10);
    if (end == text || errno == ERANGE || parsedMajor < 0 || parsedMinor < 0
        || parsedMinor > std::numeric_limits<int>::max()) return false;

    major = static_cast<int>(parsedMajor);
    minor = static_cast<int>(parsedMinor);
    return true;
}

const char* ComputeUnavailabilityReason(const FGraphicsCapabilities& capabilities)
{
    if (!VersionAtLeast(capabilities.major, capabilities.minor, 4, 3))
        return "OpenGL 4.3 is required for the compute path";
    if (!capabilities.computeShaders)
        return "compute shader support is unavailable";
    if (!capabilities.shaderStorageBuffers)
        return "shader storage buffer support is unavailable";
    return "required compute entry points are unavailable";
}

} // namespace

bool FGraphicsCapabilities::MeetsOpenGL33() const
{
    return VersionAtLeast(major, minor, 3, 3);
}

bool FGraphicsCapabilities::SupportsComputeBackend() const
{
    return VersionAtLeast(major, minor, 4, 3)
        && computeShaders
        && shaderStorageBuffers
        && requiredComputeEntryPoints;
}

FGraphicsCapabilities ProbeGraphicsCapabilities(const IGraphicsCapabilitySource& source)
{
    FGraphicsCapabilities capabilities;
    if (!source.QueryIntegerVersion(capabilities.major, capabilities.minor)
        || capabilities.major <= 0)
    {
        capabilities.major = 0;
        capabilities.minor = 0;
        ParseVersion(source.QueryVersionString(), capabilities.major, capabilities.minor);
    }

    const bool coreCompute = VersionAtLeast(capabilities.major, capabilities.minor, 4, 3);
    capabilities.computeShaders =
        coreCompute || source.HasExtension("GL_ARB_compute_shader");
    capabilities.shaderStorageBuffers =
        coreCompute || source.HasExtension("GL_ARB_shader_storage_buffer_object");
    capabilities.requiredComputeEntryPoints = source.HasRequiredComputeEntryPoints();
    return capabilities;
}

#endif // ENGINE_WITH_GL

const char* RayBackendName(ERayBackendKind backend)
{
    switch (backend)
    {
        case ERayBackendKind::Vulkan: return "Vulkan";
        case ERayBackendKind::OpenGLCompute: return "OpenGL 4.3";
        case ERayBackendKind::OpenGLCompatible: return "OpenGL 3.3";
        default: return "None";
    }
}

FBackendSelection SelectRayBackend(ERHIBackend rhi, const FGraphicsCapabilities& capabilities)
{
    if (rhi == ERHIBackend::Vulkan) return {ERayBackendKind::Vulkan, {}};
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
    if (capabilities.SupportsComputeBackend())
        return {ERayBackendKind::OpenGLCompute, {}};
    if (capabilities.MeetsOpenGL33())
        return {ERayBackendKind::OpenGLCompatible, ComputeUnavailabilityReason(capabilities)};
#endif
    return {ERayBackendKind::None, "Ray effects require Vulkan or OpenGL 3.3 or newer"};
}
