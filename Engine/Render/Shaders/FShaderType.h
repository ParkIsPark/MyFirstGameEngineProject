#pragma once
#include "FRHIDevice.h"
#include <glm/glm.hpp>
#include <array>
#include <vector>
template<class T> struct TShaderPermutationDomain {
    static std::vector<const char*> Dimensions() { return {}; }
    static bool ShouldCompilePermutation(std::uint32_t id) { return id == 0; }
    static std::vector<FShaderParameterField> Fields(std::uint32_t) { return T::Fields(); }
    static void Configure(std::uint32_t, FRHIGraphicsPipelineDesc&) {}
};
struct FShaderType {
    const char* name;
    const char* source;
    const char* stage;
    FRHIGraphicsPipelineDesc (*description)();
    std::vector<FShaderParameterField> (*fields)();
    std::vector<const char*> (*permutationDimensions)();
    bool (*shouldCompilePermutation)(std::uint32_t);
    std::vector<FShaderParameterField> (*permutationFields)(std::uint32_t);
    void (*configurePermutation)(std::uint32_t, FRHIGraphicsPipelineDesc&);
};
void RegisterGlobalShader(const FShaderType* type);
const std::vector<const FShaderType*>& RegisteredGlobalShaders();
void EnsureBuiltinShaderTypes();
#define DECLARE_GLOBAL_SHADER(T) static const FShaderType& StaticType(); static FRHIGraphicsPipelineDesc Description(); static std::vector<FShaderParameterField> Fields();
#define IMPLEMENT_GLOBAL_SHADER(T, source, stage) const FShaderType& T::StaticType() { static const FShaderType type{#T, #source, #stage, &T::Description, &T::Fields, &TShaderPermutationDomain<T>::Dimensions, &TShaderPermutationDomain<T>::ShouldCompilePermutation, &TShaderPermutationDomain<T>::Fields, &TShaderPermutationDomain<T>::Configure}; return type; } namespace { const bool T##_registered = (RegisterGlobalShader(&T::StaticType()), true); }
struct FPointShadowParameters {
    FRHITexture* uShadowCube{};
    glm::vec3 uShadowLightPosition{};
    float uShadowNear{}, uShadowFar{}, uShadowTexel{};
    int uShadowLightIndex{-1};
};
struct FPointShadowShader {
    struct FParameters { glm::mat4 uShadowMatrix{}; };
    DECLARE_GLOBAL_SHADER(FPointShadowShader)
};
struct FDepthShader {
    struct FParameters {
        glm::mat4 uViewProjection{};
        int uShadingModel{};
    };
    DECLARE_GLOBAL_SHADER(FDepthShader)
};
struct FBaseShader {
    struct FParameters {
        glm::mat4 uViewProjection{};
        int uShadingModel{};
        int uPointLightCount{};
        std::array<glm::vec3,16> uPointLightPositions{};
        std::array<glm::vec3,16> uPointLightSources{};
        glm::vec3 uEye{};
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
        FRHITexture* uShadowMask{};
        int uShadowMaskMode{};
        FPointShadowParameters shadow;
    };
    DECLARE_GLOBAL_SHADER(FLightingShader)
};
template<> struct TShaderPermutationDomain<FLightingShader> {
    static std::vector<const char*> Dimensions() { return {"LIGHT_STAGE_INDIRECT", "LIGHT_STAGE_DIRECT", "LIGHT_STAGE_SHADOW_PROJECTION"}; }
    static bool ShouldCompilePermutation(std::uint32_t id) { return id < 3 || id == 4; }
    static std::vector<FShaderParameterField> Fields(std::uint32_t) { return FLightingShader::Fields(); }
    static void Configure(std::uint32_t id, FRHIGraphicsPipelineDesc& desc) {
        if (id != 0) desc.colorFormats = {id == 4 ? ERHIPixelFormat::R8 : ERHIPixelFormat::RGBA16F};
        if (id == 2) desc.blendMode = ERHIBlendMode::Additive;
    }
};
struct FCompositeShader {
    struct FParameters {
        FRHITexture* uPositionCoverage{};
        FRHITexture* uEnvironmentAmbient{};
        FRHITexture* uSelectedDirect{};
        FRHITexture* uGIRadiance{};
        FRHITexture* uOpticalContribution{};
        FRHITexture* uEmissive{};
        int uHasOpticalContribution{};
    };
    DECLARE_GLOBAL_SHADER(FCompositeShader)
};
struct FPresentShader {
    struct FParameters {
        FRHITexture* uHDRInput{};
        float uExposureEV{};
        int uDepthView{};
    };
    DECLARE_GLOBAL_SHADER(FPresentShader)
};
template<> struct TShaderPermutationDomain<FCompositeShader> {
    static std::vector<const char*> Dimensions() { return {"GI_ON"}; }
    static bool ShouldCompilePermutation(std::uint32_t id) { return id < 2; }
    static std::vector<FShaderParameterField> Fields(std::uint32_t id);
    static void Configure(std::uint32_t, FRHIGraphicsPipelineDesc&) {}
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

struct FEditorGridShader {
    struct FParameters {
        glm::mat4 uViewProjection{};
        glm::vec3 uEye{}, uCameraRight{}, uCameraUp{}, uCameraBackward{};
        glm::vec4 uFrustum{};
        float uNearDistance{};
    };
    DECLARE_GLOBAL_SHADER(FEditorGridShader)
};
