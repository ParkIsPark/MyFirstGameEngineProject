#pragma once
#include "FShaderType.h"

struct FRayAccumulateShader {
    struct FParameters {
        FRHITexture* uCurrent{};
        FRHITexture* uHistory{};
        FRHITexture *uPositionCoverage{}, *uShadingNormal{}, *uIdentity{};
        FRHITexture *uPrevDepth{}, *uPrevNormal{}, *uPrevIdentity{};
        glm::mat4 uPrevViewProj{1.f};
        int uReproject{};
        float uCurrentWeight{};
        int uReset{};
    };
    DECLARE_GLOBAL_SHADER(FRayAccumulateShader)
};

struct FRayFilterShader {
    struct FParameters {
        FRHITexture* uInput{};
        FRHITexture* uDepth{};
        FRHITexture* uGeometricNormal{};
        FRHITexture* uIdentity{};
        glm::ivec2 uDirection{};
        int uStep{}, uAtrous{};
    };
    DECLARE_GLOBAL_SHADER(FRayFilterShader)
};
