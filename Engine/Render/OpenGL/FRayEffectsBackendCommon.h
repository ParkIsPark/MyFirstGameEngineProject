#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#pragma once

#include "IRayTracingBackend.h"
#include "FRaySceneCache.h"
#include "FRenderHistory.h"
#include "FRenderScene.h"
#include "FTextureSamplingPolicy.h"
#include "UHardwareGBuffer.h"

#include <GL/glew.h>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>

// Internal GL33/GL43 operations. Callers own state guards and candidate-resource
// transactions, including error collection, rollback, and successful commits.
namespace RayEffectsBackendCommon
{
inline constexpr unsigned ShadowBit = 1u;
inline constexpr unsigned GIBit = 2u;
inline constexpr unsigned ReflectionBit = 4u;

inline unsigned BuildEffectMask(const FRayEffectInputs& inputs)
{
    return (inputs.features.rayTracedShadows ? ShadowBit : 0u) |
        (inputs.features.rayTracedGI && inputs.quality.giSamples > 0 ? GIBit : 0u) |
        ((inputs.features.rayTracedReflections && inputs.quality.reflStrength > 0.0f) ||
         inputs.features.rayTracedTranslucency ? ReflectionBit : 0u);
}

inline bool ValidateInputs(const FRayEffectInputs& inputs, const char* backend,
                           std::string* diagnostic)
{
    if (!inputs.gbuffer || !inputs.scene ||
        !inputs.gbuffer->IsComplete() ||
        inputs.gbuffer->ContextGeneration() != inputs.contextGeneration)
    {
        if (diagnostic)
            *diagnostic = std::string(backend) + " ray effects rejected invalid immutable inputs";
        return false;
    }
    return true;
}

// The program and backend-specific texture/buffer/image bindings are already set.
inline void UploadEffectUniforms(GLuint program, const FRayEffectInputs& inputs,
                                  const FPackedRayScene& packed, unsigned mask,
                                  int maxLights)
{
    glUniform1i(glGetUniformLocation(program, "uDoShadows"), mask & ShadowBit ? 1 : 0);
    glUniform1i(glGetUniformLocation(program, "uDoGI"), mask & GIBit ? 1 : 0);
    glUniform1i(glGetUniformLocation(program, "uDoReflections"),
        inputs.features.rayTracedReflections && inputs.quality.reflStrength > 0.0f ? 1 : 0);
    glUniform1i(glGetUniformLocation(program, "uDoTranslucency"),
        inputs.features.rayTracedTranslucency ? 1 : 0);
    glUniform1i(glGetUniformLocation(program, "uPrimaryOpticsBase"),
        static_cast<int>(packed.materialTexels.size()));
    glUniform1i(glGetUniformLocation(program, "uPrimaryMaterialCount"),
        static_cast<int>(packed.primaryOpticsTexels.size() / 2u));
    glUniform1i(glGetUniformLocation(program, "uHasSky"), inputs.environmentTexture ? 1 : 0);
    glUniform1i(glGetUniformLocation(program, "uInstanceCount"), packed.instanceCount);
    glUniform3fv(glGetUniformLocation(program, "uEye"), 1,
        glm::value_ptr(inputs.scene->camera.eye));
    glUniform3fv(glGetUniformLocation(program, "uCameraBackward"), 1, glm::value_ptr(inputs.scene->camera.backward));
    glUniform1i(glGetUniformLocation(program, "uOrthographic"), inputs.scene->camera.orthographic ? 1 : 0);
    glUniform3fv(glGetUniformLocation(program, "uEnvironmentTint"), 1,
        glm::value_ptr(inputs.scene->environment.tint));
    glUniform3fv(glGetUniformLocation(program, "uSkyHorizon"), 1,
        glm::value_ptr(inputs.scene->environment.horizon));
    glUniform3fv(glGetUniformLocation(program, "uSkyZenith"), 1,
        glm::value_ptr(inputs.scene->environment.zenith));
    glUniform1f(glGetUniformLocation(program, "uSkyExponent"), inputs.scene->environment.exponent);
    glUniform1f(glGetUniformLocation(program, "uAmbientStrength"), inputs.quality.ambientStrength);
    glUniform1i(glGetUniformLocation(program, "uGISamples"),
        std::clamp(inputs.quality.giSamples, 0, 32));
    glUniform1i(glGetUniformLocation(program, "uGIBounces"),
        std::clamp(inputs.quality.giBounces, 0, 4));
    glUniform1i(glGetUniformLocation(program, "uFrameIndex"),
        TemporalShaderFrameIndex({inputs.historySignature, inputs.frameIndex, false, 1}));
    glUniform1f(glGetUniformLocation(program, "uGIStrength"), inputs.quality.giStrength);
    glUniform1f(glGetUniformLocation(program, "uReflectionStrength"), inputs.quality.reflStrength);
    glUniform1i(glGetUniformLocation(program, "uShadowSamples"),
        std::clamp(inputs.quality.shadowSamples, 1, 16));
    glUniform1f(glGetUniformLocation(program, "uShadowSoftness"),
        std::max(inputs.quality.shadowSoftness, 0.0f));
    const int lightCount = std::min<int>(maxLights, inputs.scene->pointLights.size());
    glUniform1i(glGetUniformLocation(program, "uLightCount"), lightCount);
    for (int i = 0; i < lightCount; ++i)
    {
        const std::string radiusName = "uLightRadii[" + std::to_string(i) + "]";
        glUniform1f(glGetUniformLocation(program, radiusName.c_str()), inputs.scene->pointLights[static_cast<std::size_t>(i)].attenuationRadius);
        const std::string positionName = "uLightPositions[" + std::to_string(i) + "]";
        glUniform3fv(glGetUniformLocation(program, positionName.c_str()), 1,
            glm::value_ptr(inputs.scene->pointLights[static_cast<std::size_t>(i)].worldPosition));
        const std::string sourceName = "uLightSources[" + std::to_string(i) + "]";
        glUniform3fv(glGetUniformLocation(program, sourceName.c_str()), 1,
            glm::value_ptr(inputs.scene->pointLights[static_cast<std::size_t>(i)].sourceIntensity));
    }
}

// Create only a candidate. Submitted GL work is counted here even if the caller
// later rejects the upload transaction and deletes the returned texture name.
inline bool CreateMaterialAtlas(const FPackedRayScene& packed,
                                 const FTextureSamplingPolicy& sampling,
                                 GLuint& atlas, FRayTracingBackendStats& stats)
{
    const unsigned char white[4] = {255, 255, 255, 255};
    const int width = std::max(1, packed.textureWidth);
    const int height = std::max(1, packed.textureHeight);
    const int layers = std::max(1, packed.textureLayerCount);
    glGenTextures(1, &atlas);
    stats.resourceAllocations += atlas ? 1u : 0u;
    glBindTexture(GL_TEXTURE_2D_ARRAY, atlas);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_SRGB8_ALPHA8, width, height, layers,
        0, GL_RGBA, GL_UNSIGNED_BYTE,
        packed.textureArrayRGBA.empty() ? white : packed.textureArrayRGBA.data());
    ++stats.textureUploadCalls;
    glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (sampling.anisotropySupported)
        glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY_EXT,
            sampling.EffectiveAnisotropy());
    return atlas != 0;
}
} // namespace RayEffectsBackendCommon

#endif // ENGINE_WITH_GL
