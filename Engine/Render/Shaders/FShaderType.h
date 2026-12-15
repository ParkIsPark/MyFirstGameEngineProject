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
struct FWidgetSDFShader {
    struct FParameters { glm::vec2 uViewport, uPixelSize; FRHITexture* uTexture; };
    struct FInstance { glm::vec4 box, tint, radii, shape, uvRect, clipRect; };
    DECLARE_GLOBAL_SHADER(FWidgetSDFShader)
};
struct FShadowParameters {
    FRHITexture* uShadowCube{};
    glm::vec3 uShadowLightPosition{};
    float uShadowNear{}, uShadowFar{}, uShadowTexel{};
    int uShadowLightIndex{-1};
    // Depth in ShadowProjection and forward, projected R8 mask in LightPass.
    FRHITexture* uSunShadow{};
    glm::mat4 uSunMatrix{1.f};
    float uSunTexel{}, uSunDepthScale{};
    int uSunShadowIndex{-1};
};
struct FPointShadowShader {
    struct FParameters { glm::mat4 uShadowMatrix{}; };
    DECLARE_GLOBAL_SHADER(FPointShadowShader)
};
struct FDepthShader {
    struct FParameters {
        glm::mat4 uViewProjection{};
    };
    DECLARE_GLOBAL_SHADER(FDepthShader)
};
struct FBaseShader {
    struct FParameters {
        glm::mat4 uViewProjection{};
        int uHasDiffuseTexture{};
        int uRepeatDiffuseTexture{};
        FRHITexture* uDiffuseTexture{};
        int uHasNormalTexture{}, uHasORMTexture{}, uHasEmissiveTexture{};
        FRHITexture* uNormalTexture{};
        FRHITexture* uORMTexture{};
        FRHITexture* uEmissiveTexture{};
    };
    DECLARE_GLOBAL_SHADER(FBaseShader)
};
struct FLightingShader {
    struct FParameters {
        FRHITexture* uPositionCoverage{};
        FRHITexture* uGeometricNormal{};
        FRHITexture* uShadingNormal{};
        FRHITexture* uBaseColorRoughness{};
        FRHITexture* uMaterialProperties{};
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
        int uPointLightCount{}, uDirectionalLightBase{}, uDirectionalLightCount{};
        std::array<glm::vec3,16> uPointLightRadii{};
        std::array<glm::vec3,16> uPointLightPositions{};
        std::array<glm::vec3,16> uPointLightSources{};
        FRHITexture* uShadowMask{};
        FRHITexture* uGIRadiance{};
        int uShadowMaskMode{}, uProjectSun{};
        float uRayReflectionStrength{};
        int uHasIBL{};
        FRHITexture* uIrradiance{};
        FRHITexture* uPrefilteredEnvironment{};
        FRHITexture* uBRDFLUT{};
        FShadowParameters shadow;
    };
    DECLARE_GLOBAL_SHADER(FLightingShader)
};
template<> struct TShaderPermutationDomain<FLightingShader> {
    static constexpr std::uint32_t Indirect = 1;
    static constexpr std::uint32_t IndirectWithGI = 9;
    static constexpr std::uint32_t Pbr = 1u << 4;
    static std::vector<const char*> Dimensions() {
        return {"LIGHT_STAGE_INDIRECT", "LIGHT_STAGE_DIRECT", "LIGHT_STAGE_SHADOW_PROJECTION", "GI_ON", "SHADING_PBR"};
    }
    static bool ShouldCompilePermutation(std::uint32_t id) {
        const auto stage = id & ~Pbr;
        return stage == Indirect || stage == 2 || id == 4 || stage == IndirectWithGI;
    }
    static std::vector<FShaderParameterField> Fields(std::uint32_t id);
    static void Configure(std::uint32_t id, FRHIGraphicsPipelineDesc& desc) {
        if (id == 4) desc.colorFormats = {ERHIPixelFormat::R8};
        if ((id & ~Pbr) == 2) desc.blendMode = ERHIBlendMode::Additive;
    }
};
struct FReflectionShader {
    struct FParameters {
        FRHITexture* uPositionCoverage{};
        FRHITexture* uEmissive{};
        FRHITexture* uOpticalContribution{};
    };
    DECLARE_GLOBAL_SHADER(FReflectionShader)
};
struct FPresentShader {
    struct FParameters {
        FRHITexture* uHDRInput{};
        float uExposureEV{};
        int uDepthView{}, uCopyOnly{}, uEncodeOutput{1};
        float uContrast{1.0f}, uSaturation{1.0f}, uVignetteIntensity{};
    };
    DECLARE_GLOBAL_SHADER(FPresentShader)
};
struct FPostProcessBloomShader {
    struct FParameters {
        FRHITexture *uHDRInput{}, *uSecondary{};
        glm::vec4 uBloomParams{};
        int uStage{};
    };
    DECLARE_GLOBAL_SHADER(FPostProcessBloomShader)
};
struct FPostProcessFXAAShader {
    struct FParameters {
        FRHITexture* uHDRInput{};
        int uEncodeOutput{};
    };
    DECLARE_GLOBAL_SHADER(FPostProcessFXAAShader)
};
struct FPostProcessFilterShader {
    // Permutation 0 is Tonemap with points. 1..6 follow BoxBlur..Emboss.
    static constexpr unsigned Gaussian = 2, Points = 7, LongList = 8, InlineCount = 8, MaxCount = 1024;
    struct FParameters {
        FPresentShader::FParameters tonemap;
        FRHITexture* uEyeAdaptation{};
        int uAutoExposure{};
        FRHITexture* uBloom{};
        float uBloomIntensity{};
        FRHITexture* uOriginal{};
        glm::vec4 uFilter{};
        glm::ivec2 uSplit{};
        float uInputScale = 1.f;
        // Four (type, weight, param) triples per three registers. GL reserves
        // one uniform vector per array element, even for vec3.
        std::array<glm::vec3, MaxCount / 4 * 3> uPoints{};
    };
    DECLARE_GLOBAL_SHADER(FPostProcessFilterShader)
};
template<> struct TShaderPermutationDomain<FPostProcessFilterShader> {
    static std::vector<const char*> Dimensions() { return {"BIT0","BIT1","BIT2","LONG_LIST"}; }
    static bool ShouldCompilePermutation(std::uint32_t id) { return id < 16; }
    static std::vector<FShaderParameterField> Fields(std::uint32_t id);
    static void Configure(std::uint32_t id, FRHIGraphicsPipelineDesc& desc);
};
struct FForwardShader {
    struct FParameters {
        FBaseShader::FParameters base;
        int uShadingModel{};
        int uPointLightCount{}, uDirectionalLightBase{}, uDirectionalLightCount{};
        std::array<glm::vec3,16> uPointLightRadii{};
        std::array<glm::vec3,16> uPointLightPositions{};
        std::array<glm::vec3,16> uPointLightSources{};
        glm::vec3 uEye{}, uCameraBackward{};
        int uOrthographic{};
        FRHITexture* uSky{};
        int uHasSky{};
        glm::vec3 uEnvironmentTint{}, uSkyHorizon{}, uSkyZenith{};
        float uSkyExponent{}, uAmbientStrength{};
        FShadowParameters shadow;
        int uHasIBL{};
        FRHITexture *uIrradiance{}, *uPrefilteredEnvironment{}, *uBRDFLUT{};
    };
    static std::vector<FShaderParameterField> TranslucencyFields(bool pbr);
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
