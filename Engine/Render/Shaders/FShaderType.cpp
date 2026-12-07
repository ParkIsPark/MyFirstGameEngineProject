#include "FShaderType.h"
#include "HardwareRasterShaders.h"
#include "HybridPresentationShaders.h"
#include "RasterLightingShaders.h"
#include "SharedLightingShaderSource.h"
#include "Vertex.h"
#include <cstddef>

std::vector<const FShaderType*>& MutableShaderTypes() { static std::vector<const FShaderType*> types; return types; }
void RegisterGlobalShader(const FShaderType* type) { MutableShaderTypes().push_back(type); }
const std::vector<const FShaderType*>& RegisteredGlobalShaders() { return MutableShaderTypes(); }
void EnsureBuiltinShaderTypes() { (void)FDepthShader::StaticType(); (void)FBaseShader::StaticType(); (void)FLightingShader::StaticType(); (void)FCompositeShader::StaticType(); }
static FRHIVertexLayout MeshLayout() { FRHIVertexLayout v; v.stride=sizeof(Vertex); v.attributes={{0,3,ERHIAttributeType::Float,false,offsetof(Vertex,position)},{1,3,ERHIAttributeType::Float,false,offsetof(Vertex,normal)},{2,2,ERHIAttributeType::Float,false,offsetof(Vertex,uv)}}; return v; }
FRHIGraphicsPipelineDesc FDepthShader::Description() { FRHIGraphicsPipelineDesc d; d.vertexSource=HardwareRasterShaders::Vertex; d.vertexLayout=MeshLayout(); d.colorFormats={ERHIPixelFormat::RGBA32F,ERHIPixelFormat::RGBA32F,ERHIPixelFormat::RGBA32F,ERHIPixelFormat::RGBA32F,ERHIPixelFormat::RGBA32F,ERHIPixelFormat::RG32UI,ERHIPixelFormat::RGBA16F,ERHIPixelFormat::RGBA16F}; d.depthTest=true; d.depthWrite=true; d.depthCompare=ERHIDepthCompare::Less; d.colorWriteMask.fill(0); return d; }
FRHIGraphicsPipelineDesc FBaseShader::Description() { static const std::string g=SharedLightingShaderSource::BuildHardwareGeometryShader(); FRHIGraphicsPipelineDesc d; d.vertexSource=HardwareRasterShaders::Vertex; d.geometrySource=g.c_str(); d.fragmentSource=HardwareRasterShaders::Fragment; d.vertexLayout=MeshLayout(); d.colorFormats={ERHIPixelFormat::RGBA32F,ERHIPixelFormat::RGBA32F,ERHIPixelFormat::RGBA32F,ERHIPixelFormat::RGBA32F,ERHIPixelFormat::RGBA32F,ERHIPixelFormat::RG32UI,ERHIPixelFormat::RGBA16F,ERHIPixelFormat::RGBA16F}; d.depthTest=true; d.depthCompare=ERHIDepthCompare::Equal; return d; }
FRHIGraphicsPipelineDesc FLightingShader::Description() { static const std::string f=SharedLightingShaderSource::BuildRasterLightingFragmentShader(); FRHIGraphicsPipelineDesc d; d.vertexSource=RasterLightingShaders::FullscreenVertex; d.fragmentSource=f.c_str(); d.colorFormats={ERHIPixelFormat::RGBA16F,ERHIPixelFormat::RGBA16F}; return d; }
FRHIGraphicsPipelineDesc FCompositeShader::Description() { FRHIGraphicsPipelineDesc d; d.vertexSource=HybridPresentationShaders::FullscreenVertex; d.fragmentSource=HybridPresentationShaders::CompositeFragment; d.colorFormats={ERHIPixelFormat::RGBA16F}; return d; }
std::vector<FShaderParameterField> FDepthShader::Fields() { using P=FParameters; return {
    {"uModel",offsetof(P,uModel),EShaderParameterType::Mat4},
    {"uView",offsetof(P,uView),EShaderParameterType::Mat4},
    {"uProjection",offsetof(P,uProjection),EShaderParameterType::Mat4},
    {"uNormalTransform",offsetof(P,uNormalTransform),EShaderParameterType::Mat3},
    {"uShadingModel",offsetof(P,uShadingModel),EShaderParameterType::Int},
}; }
IMPLEMENT_GLOBAL_SHADER(FDepthShader, HardwareRasterShaders::Vertex, Vertex)
std::vector<FShaderParameterField> FBaseShader::Fields() { using P=FParameters; return {
    {"uModel",offsetof(P,uModel),EShaderParameterType::Mat4},
    {"uView",offsetof(P,uView),EShaderParameterType::Mat4},
    {"uProjection",offsetof(P,uProjection),EShaderParameterType::Mat4},
    {"uNormalTransform",offsetof(P,uNormalTransform),EShaderParameterType::Mat3},
    {"uShadingModel",offsetof(P,uShadingModel),EShaderParameterType::Int},
    {"uPointLightCount",offsetof(P,uPointLightCount),EShaderParameterType::Int},
    {"uPointLightPositions",offsetof(P,uPointLightPositions),EShaderParameterType::Vec3Array,16},
    {"uPointLightSources",offsetof(P,uPointLightSources),EShaderParameterType::Vec3Array,16},
    {"uEye",offsetof(P,uEye),EShaderParameterType::Vec3},
    {"uAlbedo",offsetof(P,uAlbedo),EShaderParameterType::Vec3},
    {"uAmbient",offsetof(P,uAmbient),EShaderParameterType::Vec3},
    {"uSpecular",offsetof(P,uSpecular),EShaderParameterType::Vec3},
    {"uEmissive",offsetof(P,uEmissive),EShaderParameterType::Vec3},
    {"uShininess",offsetof(P,uShininess),EShaderParameterType::Float},
    {"uMirrorFactor",offsetof(P,uMirrorFactor),EShaderParameterType::Float},
    {"uObjectIdentity",offsetof(P,uObjectIdentity),EShaderParameterType::UInt},
    {"uMaterialIdentity",offsetof(P,uMaterialIdentity),EShaderParameterType::UInt},
    {"uUVTiling",offsetof(P,uUVTiling),EShaderParameterType::Vec2},
    {"uHasDiffuseTexture",offsetof(P,uHasDiffuseTexture),EShaderParameterType::Int},
    {"uRepeatDiffuseTexture",offsetof(P,uRepeatDiffuseTexture),EShaderParameterType::Int},
    {"uDiffuseTexture",offsetof(P,uDiffuseTexture),EShaderParameterType::Texture},
}; }
IMPLEMENT_GLOBAL_SHADER(FBaseShader, HardwareRasterShaders, Graphics)
std::vector<FShaderParameterField> FLightingShader::Fields() { using P=FParameters; return {
    {"uPositionCoverage",offsetof(P,uPositionCoverage),EShaderParameterType::Texture},
    {"uGeometricNormal",offsetof(P,uGeometricNormal),EShaderParameterType::Texture},
    {"uShadingNormalModel",offsetof(P,uShadingNormalModel),EShaderParameterType::Texture},
    {"uAlbedoShininess",offsetof(P,uAlbedoShininess),EShaderParameterType::Texture},
    {"uSpecularMirror",offsetof(P,uSpecularMirror),EShaderParameterType::Texture},
    {"uIdentity",offsetof(P,uIdentity),EShaderParameterType::Texture},
    {"uPrecomputedLighting",offsetof(P,uPrecomputedLighting),EShaderParameterType::Texture},
    {"uEmissive",offsetof(P,uEmissive),EShaderParameterType::Texture},
    {"uDepth",offsetof(P,uDepth),EShaderParameterType::Texture},
    {"uSky",offsetof(P,uSky),EShaderParameterType::Texture},
    {"uHasSky",offsetof(P,uHasSky),EShaderParameterType::Int},
    {"uDepthView",offsetof(P,uDepthView),EShaderParameterType::Int},
    {"uEye",offsetof(P,uEye),EShaderParameterType::Vec3},
    {"uCameraRight",offsetof(P,uCameraRight),EShaderParameterType::Vec3},
    {"uCameraUp",offsetof(P,uCameraUp),EShaderParameterType::Vec3},
    {"uCameraBackward",offsetof(P,uCameraBackward),EShaderParameterType::Vec3},
    {"uFrustum",offsetof(P,uFrustum),EShaderParameterType::Vec4},
    {"uNearDistance",offsetof(P,uNearDistance),EShaderParameterType::Float},
    {"uEnvironmentTint",offsetof(P,uEnvironmentTint),EShaderParameterType::Vec3},
    {"uSkyHorizon",offsetof(P,uSkyHorizon),EShaderParameterType::Vec3},
    {"uSkyZenith",offsetof(P,uSkyZenith),EShaderParameterType::Vec3},
    {"uSkyExponent",offsetof(P,uSkyExponent),EShaderParameterType::Float},
    {"uAmbientStrength",offsetof(P,uAmbientStrength),EShaderParameterType::Float},
    {"uPointLightCount",offsetof(P,uPointLightCount),EShaderParameterType::Int},
    {"uPointLightPositions",offsetof(P,uPointLightPositions),EShaderParameterType::Vec3Array,16},
    {"uPointLightSources",offsetof(P,uPointLightSources),EShaderParameterType::Vec3Array,16},
}; }
IMPLEMENT_GLOBAL_SHADER(FLightingShader, RasterLightingShaders, Graphics)
std::vector<FShaderParameterField> FCompositeShader::Fields() { using P=FParameters; return {
    {"uPositionCoverage",offsetof(P,uPositionCoverage),EShaderParameterType::Texture},
    {"uEnvironmentAmbient",offsetof(P,uEnvironmentAmbient),EShaderParameterType::Texture},
    {"uSelectedDirect",offsetof(P,uSelectedDirect),EShaderParameterType::Texture},
    {"uGIRadiance",offsetof(P,uGIRadiance),EShaderParameterType::Texture},
    {"uOpticalContribution",offsetof(P,uOpticalContribution),EShaderParameterType::Texture},
    {"uEmissive",offsetof(P,uEmissive),EShaderParameterType::Texture},
    {"uHasGIRadiance",offsetof(P,uHasGIRadiance),EShaderParameterType::Int},
    {"uHasOpticalContribution",offsetof(P,uHasOpticalContribution),EShaderParameterType::Int},
}; }
IMPLEMENT_GLOBAL_SHADER(FCompositeShader, HybridPresentationShaders, Graphics)
