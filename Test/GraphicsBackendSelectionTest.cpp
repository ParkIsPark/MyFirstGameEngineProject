// Current complete recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name GraphicsBackendSelectionTest
// Prerequisite: Engine.sln Debug|Win32. Older direct compile examples follow.
// & 'C:\msys64\ucrt64\bin\g++.exe' -std=c++17 -Wall -Wextra -pedantic -I./Engine/Render -I./Engine/RHI Test/GraphicsBackendSelectionTest.cpp Engine/Render/FGraphicsCapabilities.cpp -o GraphicsBackendSelectionTest.exe; if ($LASTEXITCODE -eq 0) { .\GraphicsBackendSelectionTest.exe }
#include "FGraphicsCapabilities.h"

#include <cassert>
#include <iostream>
#include <string>

namespace
{
class FProbeSource final : public IGraphicsCapabilitySource
{
public:
    bool integerVersionAvailable = true;
    int integerMajor = 0;
    int integerMinor = 0;
    const char* versionString = nullptr;
    bool computeExtension = false;
    bool storageExtension = false;
    bool entryPoints = false;

    bool QueryIntegerVersion(int& major, int& minor) const override
    {
        major = integerMajor;
        minor = integerMinor;
        return integerVersionAvailable;
    }

    const char* QueryVersionString() const override { return versionString; }

    bool HasExtension(const char* extensionName) const override
    {
        if (std::string(extensionName) == "GL_ARB_compute_shader") return computeExtension;
        if (std::string(extensionName) == "GL_ARB_shader_storage_buffer_object")
            return storageExtension;
        return false;
    }

    bool HasRequiredComputeEntryPoints() const override { return entryPoints; }
};

FGraphicsCapabilities Capabilities(int major,
                                   int minor,
                                   bool computeShaders = false,
                                   bool shaderStorageBuffers = false,
                                   bool requiredComputeEntryPoints = false)
{
    FGraphicsCapabilities result;
    result.major = major;
    result.minor = minor;
    result.computeShaders = computeShaders;
    result.shaderStorageBuffers = shaderStorageBuffers;
    result.requiredComputeEntryPoints = requiredComputeEntryPoints;
    return result;
}

void CheckVersionBoundary()
{
    assert(!Capabilities(3, 2).MeetsOpenGL33());
    assert(Capabilities(3, 3).MeetsOpenGL33());
    assert(Capabilities(4, 0).MeetsOpenGL33());
    assert(!Capabilities(4, 2, true, true, true).SupportsComputeBackend());
    assert(Capabilities(4, 3, true, true, true).SupportsComputeBackend());
}

void CheckCapabilityProbeUsesIntegerVersionAndSafeStringFallback()
{
    FProbeSource integerSource;
    integerSource.integerMajor = 4;
    integerSource.integerMinor = 3;
    integerSource.entryPoints = true;

    const FGraphicsCapabilities integerResult = ProbeGraphicsCapabilities(integerSource);
    assert(integerResult.major == 4);
    assert(integerResult.minor == 3);
    assert(integerResult.computeShaders);
    assert(integerResult.shaderStorageBuffers);
    assert(integerResult.requiredComputeEntryPoints);

    FProbeSource stringSource;
    stringSource.integerVersionAvailable = false;
    stringSource.versionString = "4.3.0 Vendor Driver";
    stringSource.entryPoints = true;

    const FGraphicsCapabilities stringResult = ProbeGraphicsCapabilities(stringSource);
    assert(stringResult.major == 4);
    assert(stringResult.minor == 3);
    assert(stringResult.SupportsComputeBackend());

    FProbeSource extensionSource;
    extensionSource.integerMajor = 3;
    extensionSource.integerMinor = 3;
    extensionSource.computeExtension = true;
    extensionSource.storageExtension = true;
    extensionSource.entryPoints = true;
    const FGraphicsCapabilities extensionResult = ProbeGraphicsCapabilities(extensionSource);
    assert(extensionResult.computeShaders);
    assert(extensionResult.shaderStorageBuffers);
    assert(!extensionResult.SupportsComputeBackend());

    FProbeSource malformedSource;
    malformedSource.integerVersionAvailable = false;
    malformedSource.versionString = "OpenGL ES vendor text";
    const FGraphicsCapabilities malformedResult = ProbeGraphicsCapabilities(malformedSource);
    assert(malformedResult.major == 0);
    assert(malformedResult.minor == 0);
    assert(!malformedResult.MeetsOpenGL33());

    FProbeSource overflowSource;
    overflowSource.integerVersionAvailable = false;
    overflowSource.versionString = "999999999999999999999.3 invalid";
    const FGraphicsCapabilities overflowResult = ProbeGraphicsCapabilities(overflowSource);
    assert(overflowResult.major == 0);
    assert(overflowResult.minor == 0);
}

void CheckRHISelection()
{
    const auto vulkan = SelectRayBackend(ERHIBackend::Vulkan, {});
    assert(vulkan.IsAvailable() && vulkan.selected == ERayBackendKind::Vulkan);
    assert(vulkan.fallbackReason.empty());
    assert(std::string(RayBackendName(vulkan.selected)) == "Vulkan");

    const auto tooOld = SelectRayBackend(ERHIBackend::OpenGL, Capabilities(3, 2));
    assert(!tooOld.IsAvailable() && tooOld.selected == ERayBackendKind::None);
    assert(tooOld.fallbackReason.find("OpenGL 3.3") != std::string::npos);

    const auto compute = SelectRayBackend(ERHIBackend::OpenGL, Capabilities(4, 3, true, true, true));
    assert(compute.IsAvailable() && compute.selected == ERayBackendKind::OpenGLCompute);
    assert(compute.fallbackReason.empty());

    const struct {
        FGraphicsCapabilities capabilities;
        const char* reason;
    } fallbackCases[] = {
        {Capabilities(3, 3), "OpenGL 4.3"},
        {Capabilities(4, 2, true, true, true), "OpenGL 4.3"},
        {Capabilities(4, 3, false, true, true), "compute shader support"},
        {Capabilities(4, 3, true, false, true), "shader storage buffer support"},
        {Capabilities(4, 3, true, true, false), "compute entry points"},
    };
    for (const auto& fallback : fallbackCases)
    {
        const auto fragment = SelectRayBackend(ERHIBackend::OpenGL, fallback.capabilities);
        assert(fragment.IsAvailable() && fragment.selected == ERayBackendKind::OpenGLCompatible);
        assert(fragment.fallbackReason.find(fallback.reason) != std::string::npos);
        const auto sameVulkan = SelectRayBackend(ERHIBackend::Vulkan, fallback.capabilities);
        assert(sameVulkan.selected == ERayBackendKind::Vulkan && sameVulkan.fallbackReason.empty());
    }
}
} // namespace

int main()
{
    CheckVersionBoundary();
    CheckCapabilityProbeUsesIntegerVersionAndSafeStringFallback();
    CheckRHISelection();
    std::cout << "GraphicsBackendSelectionTest passed\n";
    return 0;
}
