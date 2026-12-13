#pragma once

#include "../Mesh/Material.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>

class FRHITexture;
// Logical shading meanings shared by all physical renderer implementations.
// Flat uses a per-primitive geometric normal, Gouraud interpolates vertex-lit
// color, and Phong and PBR use per-pixel deferred lighting.
enum class ERenderShadingModel
{
    Flat = 0,
    Gouraud = 1,
    Phong = 2,
    Pbr = 3,
};

constexpr bool IsDeferredShading(ERenderShadingModel model)
{
    return model == ERenderShadingModel::Phong || model == ERenderShadingModel::Pbr;
}

// Logical material and surface data for one covered G-buffer pixel.
struct FLogicalGBufferSample
{
    bool valid = false;
    float coverage = 0.0f;
    float depth = 1.0f;
    glm::vec3 worldPosition = glm::vec3(0.0f);
    glm::vec3 geometricNormal = glm::vec3(0.0f, 0.0f, 1.0f);
    glm::vec3 shadingNormal = glm::vec3(0.0f, 0.0f, 1.0f);
    glm::vec3 baseColor = glm::vec3(0.8f);
    float metallic = 0.0f;
    float specular = 0.5f;
    float roughness = 0.5f;
    float ao = 1.0f;
    float microOcclusion = 1.0f;
    glm::vec3 emissive = glm::vec3(0.0f);
    EMaterialBlendMode blendMode = EMaterialBlendMode::Opaque;
    float opacity = 1.0f;
    float refraction = 1.52f;
    glm::vec3 transmittanceColor = glm::vec3(1.0f);
    float transmittanceDistance = 1.0f;
    bool castRayTracedShadows = true;
    std::uint32_t objectIdentity = 0;
    std::uint32_t materialIdentity = 0;
};

// Opaque pass-to-pass surface identity. It intentionally carries no OpenGL
// texture/FBO/SSBO terminology; physical backends map their resources to this
// common view without allocating through the contract itself.
struct FRenderOutputView
{
    std::uint64_t identity = 0;
    int width = 0;
    int height = 0;
    bool valid = false;
};

struct FRayEffectOutputs
{
    // Contribution-weighted RGB visibility for the sum of direct lights.
    std::optional<FRenderOutputView> shadowMaskTarget;
    std::optional<FRenderOutputView> globalIlluminationTarget;
    std::optional<FRenderOutputView> opticalContributionTarget;
    FRHITexture* shadowMaskResource = nullptr;
    FRHITexture* globalIlluminationResource = nullptr;
    FRHITexture* opticalContributionResource = nullptr;
    bool accumulateOptics = false; // Stochastic GGX glass only.
};
