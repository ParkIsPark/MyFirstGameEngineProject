#pragma once
#include "FRHIDevice.h"
#include <glm/glm.hpp>
#include <array>
#include <vector>
struct FShaderType {
    const char* name;
    const char* source;
    const char* stage;
    FRHIGraphicsPipelineDesc (*description)();
    std::vector<FShaderParameterField> (*fields)();
};
void RegisterGlobalShader(const FShaderType* type);
const std::vector<const FShaderType*>& RegisteredGlobalShaders();
void EnsureBuiltinShaderTypes();
#define DECLARE_GLOBAL_SHADER(T) static const FShaderType& StaticType(); static FRHIGraphicsPipelineDesc Description(); static std::vector<FShaderParameterField> Fields();
#define IMPLEMENT_GLOBAL_SHADER(T, source, stage) const FShaderType& T::StaticType() { static const FShaderType type{#T, #source, #stage, &T::Description, &T::Fields}; return type; } namespace { const bool T##_registered = (RegisterGlobalShader(&T::StaticType()), true); }
struct FPointShadowParameters {
    FRHITexture* uShadowCube{};
    glm::vec3 uShadowLightPosition{};
    float uShadowNear{}, uShadowFar{}, uShadowTexel{};
    int uShadowLightIndex{-1};
};
struct FPointShadowShader {
    struct FParameters { glm::mat4 uModel{}, uShadowMatrix{}; };
    DECLARE_GLOBAL_SHADER(FPointShadowShader)
};
struct FDepthShader {
    struct FParameters {
        glm::mat4 uModel{};
        glm::mat4 uView{};
        glm::mat4 uProjection{};
        glm::mat3 uNormalTransform{};
        int uShadingModel{};
    };
    DECLARE_GLOBAL_SHADER(FDepthShader)
};
struct FBaseShader {
    struct FParameters {
        glm::mat4 uModel{};
        glm::mat4 uView{};
        glm::mat4 uProjection{};
        glm::mat3 uNormalTransform{};
        int uShadingModel{};
        int uPointLightCount{};
        std::array<glm::vec3,16> uPointLightPositions{};
        std::array<glm::vec3,16> uPointLightSources{};
        glm::vec3 uEye{};
        glm::vec3 uAlbedo{};
        glm::vec3 uAmbient{};
        glm::vec3 uSpecular{};
        glm::vec3 uEmissive{};
        float uShininess{};
        float uMirrorFactor{};
        unsigned uObjectIdentity{};
        unsigned uMaterialIdentity{};
        glm::vec2 uUVTiling{};
        int uHasDiffuseTexture{};
        int uRepeatDiffuseTexture{};
        FRHITexture* uDiffuseTexture{};
    };
    DECLARE_GLOBAL_SHADER(FBaseShader)
};
struct FLightingShader {
    struct FParameters {
        FRHITexture* uPositionCoverage{};
        FRHITexture* uGeometricNormal{};
        FRHITexture* uShadingNormalModel{};
        FRHITexture* uAlbedoShininess{};
        FRHITexture* uSpecularMirror{};
        FRHITexture* uIdentity{};
        FRHITexture* uPrecomputedLighting{};
        FRHITexture* uEmissive{};
        FRHITexture* uDepth{};
        FRHITexture* uSky{};
        int uHasSky{};
        int uDepthView{};
        glm::vec3 uEye{};
        glm::vec3 uCameraRight{};
        glm::vec3 uCameraUp{};
        glm::vec3 uCameraBackward{};
        glm::vec4 uFrustum{};
        float uNearDistance{};
        glm::vec3 uEnvironmentTint{};
        glm::vec3 uSkyHorizon{};
        glm::vec3 uSkyZenith{};
        float uSkyExponent{};
        float uAmbientStrength{};
        int uPointLightCount{};
        std::array<glm::vec3,16> uPointLightPositions{};
        std::array<glm::vec3,16> uPointLightSources{};
        FPointShadowParameters shadow;
    };
    DECLARE_GLOBAL_SHADER(FLightingShader)
};
struct FCompositeShader {
    struct FParameters {
        FRHITexture* uPositionCoverage{};
        FRHITexture* uEnvironmentAmbient{};
        FRHITexture* uSelectedDirect{};
        FRHITexture* uGIRadiance{};
        FRHITexture* uOpticalContribution{};
        FRHITexture* uEmissive{};
        int uHasGIRadiance{};
        int uHasOpticalContribution{};
    };
    DECLARE_GLOBAL_SHADER(FCompositeShader)
};
struct FForwardShader {
    struct FParameters {
        FBaseShader::FParameters base;
        FRHITexture* uSky{};
        int uHasSky{};
        glm::vec3 uEnvironmentTint{}, uSkyHorizon{}, uSkyZenith{};
        float uSkyExponent{}, uAmbientStrength{};
        FPointShadowParameters shadow;
    };
    DECLARE_GLOBAL_SHADER(FForwardShader)
};
struct FForwardBackgroundShader {
    struct FParameters {
        FRHITexture* uSky{};
        FRHITexture* uDepth{};
        int uHasSky{}, uDepthView{};
        glm::vec3 uCameraRight{}, uCameraUp{}, uCameraBackward{};
        glm::vec4 uFrustum{};
        float uNearDistance{};
        glm::vec3 uSkyHorizon{}, uSkyZenith{};
        float uSkyExponent{};
    };
    DECLARE_GLOBAL_SHADER(FForwardBackgroundShader)
};
