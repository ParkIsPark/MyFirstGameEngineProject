#pragma once

#include "RHIResources.h"
#include <glm/vec3.hpp>
#include <memory>

class FRHICommandList;
class FRHIDevice;
struct FRenderEnvironment;

struct FEnvironmentIBLTextures
{
    FRHITexture* irradiance = nullptr;
    FRHITexture* prefiltered = nullptr;
    FRHITexture* brdfLUT = nullptr;
};

// Owned by the Vulkan raster lighting pass, with no dependency on the ray backend.
class FEnvironmentIBL
{
public:
    bool SetSource(const FRHITexture* hdri, const FRenderEnvironment& environment);
    bool Prepare(FRHIDevice&, FRHICommandList&, const FRHITexture* hdri, std::string& diagnostic);
    FEnvironmentIBLTextures Textures() const;
    void Reset();
    std::uint64_t Allocations() const { return allocations_; }
    std::uint64_t Releases() const { return releases_; }

private:
    void ReleaseCubemaps();

    std::uint64_t sourceId_ = 0;
    std::uint64_t allocations_ = 0;
    std::uint64_t releases_ = 0;
    glm::vec3 horizon_{};
    glm::vec3 zenith_{};
    float exponent_ = 0.0f;
    std::unique_ptr<FRHITexture> irradiance_;
    std::unique_ptr<FRHITexture> prefiltered_;
    std::unique_ptr<FRHITexture> brdfLUT_;
};
