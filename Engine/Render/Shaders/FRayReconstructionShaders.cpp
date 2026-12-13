#include "FRayReconstructionShaders.h"
#include "RayEffectsReconstructionShaders.h"
#include "FGlobalShaderMap.h"
#include <cstddef>

FRHIGraphicsPipelineDesc FRayAccumulateShader::Description() {
    FRHIGraphicsPipelineDesc desc; desc.shaderName="RayAccumulate";
    desc.vertexSource=RayEffectsReconstructionShaders::FullscreenVertex;
    static const std::string source = std::string("#version 330 core\n") + RayEffectsReconstructionShaders::History +
                          RayEffectsReconstructionShaders::AccumulateFragment;
    desc.fragmentSource = source.c_str();
    desc.colorFormats={ERHIPixelFormat::RGBA16F}; return desc;
}
std::vector<FShaderParameterField> FRayAccumulateShader::Fields() {
    using P=FParameters; return {
        {"uCurrent",offsetof(P,uCurrent),EShaderParameterType::Texture},
        {"uHistory",offsetof(P,uHistory),EShaderParameterType::Texture},
        {"uPositionCoverage",offsetof(P,uPositionCoverage),EShaderParameterType::Texture},
        {"uShadingNormal",offsetof(P,uShadingNormal),EShaderParameterType::Texture},
        {"uIdentity",offsetof(P,uIdentity),EShaderParameterType::Texture},
        {"uPrevDepth",offsetof(P,uPrevDepth),EShaderParameterType::Texture},
        {"uPrevNormal",offsetof(P,uPrevNormal),EShaderParameterType::Texture},
        {"uPrevIdentity",offsetof(P,uPrevIdentity),EShaderParameterType::Texture},
        {"uPrevViewProj",offsetof(P,uPrevViewProj),EShaderParameterType::Mat4},
        {"uReproject",offsetof(P,uReproject),EShaderParameterType::Int},
        {"uCurrentWeight",offsetof(P,uCurrentWeight),EShaderParameterType::Float},
        {"uReset",offsetof(P,uReset),EShaderParameterType::Int},
    };
}
IMPLEMENT_GLOBAL_SHADER(FRayAccumulateShader, RayEffectsReconstructionShaders, Graphics)

FRHIGraphicsPipelineDesc FRayFilterShader::Description() {
    FRHIGraphicsPipelineDesc desc; desc.shaderName="RayFilter";
    desc.vertexSource=RayEffectsReconstructionShaders::FullscreenVertex;
    desc.fragmentSource=RayEffectsReconstructionShaders::EdgeAwareFragment;
    desc.colorFormats={ERHIPixelFormat::RGBA16F}; return desc;
}
std::vector<FShaderParameterField> FRayFilterShader::Fields() {
    using P=FParameters; return {
        {"uInput",offsetof(P,uInput),EShaderParameterType::Texture},
        {"uDepth",offsetof(P,uDepth),EShaderParameterType::Texture},
        {"uGeometricNormal",offsetof(P,uGeometricNormal),EShaderParameterType::Texture},
        {"uIdentity",offsetof(P,uIdentity),EShaderParameterType::Texture},
        {"uDirection",offsetof(P,uDirection),EShaderParameterType::IVec2},
        {"uStep",offsetof(P,uStep),EShaderParameterType::Int},
        {"uAtrous",offsetof(P,uAtrous),EShaderParameterType::Int},
    };
}
IMPLEMENT_GLOBAL_SHADER(FRayFilterShader, RayEffectsReconstructionShaders, Graphics)

namespace {
const bool lazyAccumulate=(RegisterLazyGlobalShader(&FRayAccumulateShader::StaticType()),true);
const bool lazyFilter=(RegisterLazyGlobalShader(&FRayFilterShader::StaticType()),true);
}
