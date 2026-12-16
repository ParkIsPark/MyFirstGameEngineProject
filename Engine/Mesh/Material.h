#pragma once
#include "../Core/EngineAPI.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>
#include <string>
#include <array>

// UV addressing for the diffuse texture. GL sampler wrap is texture-wide, so
// per-material wrap is applied in SampleDiffuse / the shader (P3 decision).
enum class EWrapMode { Repeat, Clamp };
enum class EMaterialBlendMode { Opaque, Translucent };

inline bool IsAlphaBlendedMaterial(EMaterialBlendMode mode, bool rayTracedGlass, float opacity)
{
    return mode == EMaterialBlendMode::Translucent && !rayTracedGlass && opacity < 1.0f;
}

struct FMaterialTexturePixels
{
    std::vector<unsigned char> data;
    int width = 0, height = 0, channels = 0;
};

// Authoring values are linear PBR material properties.
struct ENGINE_API Material
{
    Material();

    glm::vec3 baseColor = glm::vec3(0.8f);
    float metallic = 0.0f;
    float specular = 0.5f;
    float roughness = 0.5f;
    float ao = 1.0f;
    float microOcclusion = 1.0f;
    glm::vec3    emissive  = glm::vec3(0.0f); // emissive : light emitted by the surface itself; propagates through GI bounces
    unsigned int texture   = 0;               // OpenGL texture object ID (0 = no texture)

    // CPU-side raw pixel data for ray tracer / sampler texture lookup
    std::vector<unsigned char> texData;
    int texWidth    = 0;
    int texHeight   = 0;
    int texChannels = 0;

    // ---- diffuse texture (P3) ----
    std::string diffuseTexPath;                 // Content-relative; empty = untextured
    std::string normalTexPath, ormTexPath, emissiveTexPath, displacementTexPath;
    bool bTessellation = false;
    float displacementMagnitude = 4.0f;
    float displacementCenter = 0.5f;
    FMaterialTexturePixels normalPixels, ormPixels, emissivePixels, displacementPixels;
    // Runtime-only source revisions; copied with resident pixel data during clones.
    std::array<std::string, 5> loadedTexturePaths{};
    std::array<std::uint64_t, 5> loadedTextureRevisions{};
    EWrapMode   wrapMode = EWrapMode::Repeat;   // per-material UV addressing
    glm::vec2   uvTiling = glm::vec2(1.0f);     // UV scale before wrap

    EMaterialBlendMode blendMode = EMaterialBlendMode::Opaque;
    float opacity = 1.0f;
    bool rayTracedGlass = false;
    float refraction = 1.52f;
    glm::vec3 transmittanceColor = glm::vec3(1.0f);
    float transmittanceDistance = 1.0f;
    bool castRayTracedShadows = true;
    bool twoSided = false;

    // Bidirectional serialization (PBR values + texture fields).
    void Serialize(class FArchive& ar);
    void SanitizeOptics();

    std::uint64_t RuntimeRevision() const { return runtimeRevision_; }
    void MarkRuntimeDirty();

    // CPU diffuse sample at uv (applies uvTiling + wrapMode, sRGB->linear).
    // Returns the converted diffuse when there is no CPU texture data.
    glm::vec3 SampleDiffuse(glm::vec2 uv) const;

private:
    // Runtime-only invalidation token. Material text and mesh assets never
    // persist it; reload mutations advance it monotonically for render caches.
    std::uint64_t runtimeRevision_ = 0;
};
