#pragma once

#include "RHIDefinitions.h"

#include <string>

struct FGraphicsCapabilities
{
    int major = 0;
    int minor = 0;
    bool computeShaders = false;
    bool shaderStorageBuffers = false;
    bool requiredComputeEntryPoints = false;

    bool MeetsOpenGL33() const;
    bool SupportsComputeBackend() const;
};

class IGraphicsCapabilitySource
{
public:
    virtual ~IGraphicsCapabilitySource() = default;

    virtual bool QueryIntegerVersion(int& major, int& minor) const = 0;
    virtual const char* QueryVersionString() const = 0;
    virtual bool HasExtension(const char* extensionName) const = 0;
    virtual bool HasRequiredComputeEntryPoints() const = 0;
};

FGraphicsCapabilities ProbeGraphicsCapabilities(const IGraphicsCapabilitySource& source);

enum class ERayBackendKind
{
    None,
    Vulkan,
    OpenGLCompute,
    OpenGLCompatible,
};

const char* RayBackendName(ERayBackendKind backend);

struct FBackendSelection
{
    ERayBackendKind selected = ERayBackendKind::None;
    std::string fallbackReason;

    bool IsAvailable() const { return selected != ERayBackendKind::None; }
};

FBackendSelection SelectRayBackend(ERHIBackend rhi, const FGraphicsCapabilities& capabilities);
