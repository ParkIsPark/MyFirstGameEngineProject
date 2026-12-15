#include "FShaderType.h"
#include "FGlobalShaderMap.h"
#include "HardwareRasterShaders.h"
#include "HybridPresentationShaders.h"
#include "PostProcessFilterShaders.h"
#include "RasterLightingShaders.h"
#include "SharedLightingShaderSource.h"
#include "Vertex.h"
#include "FMeshDrawCommand.h"
#include "UHardwareGBuffer.h"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <stdexcept>

std::vector<const FShaderType*>& MutableShaderTypes() { static std::vector<const FShaderType*> types; return types; }
void RegisterGlobalShader(const FShaderType* type) { MutableShaderTypes().push_back(type); }
const std::vector<const FShaderType*>& RegisteredGlobalShaders() { return MutableShaderTypes(); }
void EnsureBuiltinShaderTypes() {
    (void)FDepthShader::StaticType();
    (void)FPointShadowShader::StaticType();
    (void)FBaseShader::StaticType();
    (void)FLightingShader::StaticType();
    (void)FReflectionShader::StaticType();
    (void)FPresentShader::StaticType();
    (void)FForwardShader::StaticType();
    (void)FForwardBackgroundShader::StaticType();
    static const bool editorGridRegistered = (RegisterLazyGlobalShader(&FEditorGridShader::StaticType()), true);
    (void)editorGridRegistered;
    static const bool filtersRegistered = (RegisterLazyGlobalShader(&FPostProcessFilterShader::StaticType()), true);
    (void)filtersRegistered;
    static const bool bloomRegistered = (RegisterLazyGlobalShader(&FPostProcessBloomShader::StaticType()), true);
    (void)bloomRegistered;
    static const bool fxaaRegistered = (RegisterLazyGlobalShader(&FPostProcessFXAAShader::StaticType()), true);
    (void)fxaaRegistered;
    static const bool widgetRegistered = (RegisterLazyGlobalShader(&FWidgetSDFShader::StaticType()), true);
    (void)widgetRegistered;
}
FRHIGraphicsPipelineDesc FWidgetSDFShader::Description() {
    FRHIGraphicsPipelineDesc d;
    d.shaderName = "WidgetSDF";
    d.colorFormats = {ERHIPixelFormat::RGBA8};
    d.blendMode = ERHIBlendMode::PremultipliedAlpha;
    d.vertexLayout.stride = sizeof(glm::vec2);
    d.vertexLayout.attributes = {{0, 2}};
    d.instanceLayout.stride = sizeof(FInstance);
    static_assert(sizeof(FInstance) == 6 * sizeof(glm::vec4));
    for (unsigned i = 0; i < 6; ++i)
        d.instanceLayout.attributes.push_back({i+1, 4, ERHIAttributeType::Float, false, i * sizeof(glm::vec4), 1});
    d.vertexSource = R"GLSL(#version 330 core
layout(location=0) in vec2 corner;
layout(location=1) in vec4 box;
layout(location=2) in vec4 tint;
layout(location=3) in vec4 radii;
layout(location=4) in vec4 shape;
layout(location=5) in vec4 uvRect;
layout(location=6) in vec4 clipRect;
uniform vec2 uViewport;
uniform vec2 uPixelSize;

out vec2 p;
out vec2 uv;
flat out vec2 extent;
flat out vec4 color;
flat out vec4 radius;
flat out vec4 params;
flat out vec4 clip;

void main() {
    extent = 0.5 * box.zw;
    // The border straddles the signed edge. Leave room for both it and AA.
    vec2 pad = shape.x < 3.0 ? 0.5 * (shape.y + uPixelSize) : vec2(0.0);
    p = (2.0 * corner - 1.0) * (extent + pad);
    vec2 center = box.xy + extent;
    vec2 ndc = (center + p) / uViewport * 2.0 - 1.0;
    gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);
    uv = mix(uvRect.xy, uvRect.zw, corner);
    color = tint;
    radius = radii;
    params = shape;
    clip = clipRect - center.xyxy;
}
)GLSL";
    d.fragmentSource = R"GLSL(#version 330 core
in vec2 p;
in vec2 uv;
flat in vec2 extent;
flat in vec4 color;
flat in vec4 radius;
flat in vec4 params;
flat in vec4 clip;
layout(location=0) out vec4 outColor;
uniform sampler2D uTexture;

float roundedBox(float limit) {
    vec2 pair = p.y < 0.0 ? radius.xy : radius.wz;
    float r = clamp(p.x < 0.0 ? pair.x : pair.y, 0.0, limit);
    vec2 q = abs(p) - extent + r;
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}

void main() {
    int kind = int(params.x);
    vec4 c = color;
    if (any(lessThan(p, clip.xy)) || any(greaterThanEqual(p, clip.zw))) c.a = 0.0;
    if (kind >= 3) {
        vec4 texel = texture(uTexture, uv);
        if (kind == 4) c.a *= texel.r;
        else c *= texel;
    } else {
        float outer = min(extent.x, extent.y);
        float d = roundedBox(outer);
        if (kind == 1) d = length(p) - outer;
        if (kind == 2) {
            float inner = clamp(params.z, 0.0, outer);
            d = abs(length(p) - (outer + inner) * 0.5) - (outer - inner) * 0.5;
            // Clockwise from twelve o'clock. Intersect the ring with a wedge.
            if (params.w <= 0.0) c.a = 0.0;
            if (params.w < 1.0) {
                float end = params.w * 6.28318530718;
                float endDistance = dot(p, vec2(cos(end), sin(end)));
                d = max(d, params.w <= 0.5 ? max(-p.x, endDistance) : min(-p.x, endDistance));
            }
        }
        if (params.y > 0.0) d = abs(d) - params.y * 0.5;
        // Reversing smoothstep edges directly is undefined in GLSL.
        float halfPixel = 0.5 * max(fwidth(d), 1e-5);
        c.a *= 1.0 - smoothstep(-halfPixel, halfPixel, d);
    }
    outColor = vec4(c.rgb * c.a, c.a);
}
)GLSL";
    return d;
}
std::vector<FShaderParameterField> FWidgetSDFShader::Fields() {
    return {{"uViewport", offsetof(FParameters, uViewport), EShaderParameterType::Vec2},
            {"uPixelSize", offsetof(FParameters, uPixelSize), EShaderParameterType::Vec2},
            {"uTexture", offsetof(FParameters, uTexture), EShaderParameterType::Texture}};
}
IMPLEMENT_GLOBAL_SHADER(FWidgetSDFShader, WidgetSDF, Graphics)

static FRHIVertexLayout MeshLayout() { FRHIVertexLayout v; v.stride=sizeof(Vertex); v.attributes={{0,3,ERHIAttributeType::Float,false,offsetof(Vertex,position)},{1,3,ERHIAttributeType::Float,false,offsetof(Vertex,normal)},{2,2,ERHIAttributeType::Float,false,offsetof(Vertex,uv)},{15,4,ERHIAttributeType::Float,false,offsetof(Vertex,tangent)}}; return v; }
static std::vector<ERHIPixelFormat> GBufferFormats()
{
    std::vector<ERHIPixelFormat> formats;
    for (unsigned i = 0; i < static_cast<unsigned>(EHardwareGBufferSemantic::Count); ++i)
        formats.push_back(UHardwareGBuffer::PooledColorDesc(i, 1, 1).format);
    return formats;
}
static void AppendShadowFields(std::vector<FShaderParameterField>& f, std::size_t base) {
 using P=FShadowParameters;
 f.push_back({"uShadowCube",base+offsetof(P,uShadowCube),EShaderParameterType::Texture});
 f.push_back({"uShadowLightPosition",base+offsetof(P,uShadowLightPosition),EShaderParameterType::Vec3});
 f.push_back({"uShadowNear",base+offsetof(P,uShadowNear),EShaderParameterType::Float});
 f.push_back({"uShadowFar",base+offsetof(P,uShadowFar),EShaderParameterType::Float});
 f.push_back({"uShadowTexel",base+offsetof(P,uShadowTexel),EShaderParameterType::Float});
 f.push_back({"uSunShadow",base+offsetof(P,uSunShadow),EShaderParameterType::Texture,1,true});
 f.push_back({"uSunMatrix",base+offsetof(P,uSunMatrix),EShaderParameterType::Mat4,1,true});
 f.push_back({"uSunTexel",base+offsetof(P,uSunTexel),EShaderParameterType::Float,1,true});
 f.push_back({"uSunDepthScale",base+offsetof(P,uSunDepthScale),EShaderParameterType::Float,1,true});
 f.push_back({"uSunShadowIndex",base+offsetof(P,uSunShadowIndex),EShaderParameterType::Int,1,true});
 f.push_back({"uShadowLightIndex",base+offsetof(P,uShadowLightIndex),EShaderParameterType::Int});
}
FRHIGraphicsPipelineDesc FPointShadowShader::Description() {
 static const char* vertex=R"GLSL(#version 330 core
 layout(location=0) in vec3 aPosition;
 layout(location=3) in mat4 aModel; uniform mat4 uShadowMatrix;
 void main(){ gl_Position=uShadowMatrix*aModel*vec4(aPosition,1.0); }
 )GLSL";
 FRHIGraphicsPipelineDesc d; d.shaderName="PointShadow"; d.vertexSource=vertex; d.vertexLayout=MeshLayout(); d.instanceLayout=MeshInstanceLayout();
 d.depthTest=true; d.depthWrite=true; d.cullMode=ERHICullMode::Back; d.colorWriteMask.fill(0); return d;
}
std::vector<FShaderParameterField> FPointShadowShader::Fields() { using P=FParameters; return { {"uShadowMatrix",offsetof(P,uShadowMatrix),EShaderParameterType::Mat4}}; }
IMPLEMENT_GLOBAL_SHADER(FPointShadowShader, PointShadow, Vertex)
FRHIGraphicsPipelineDesc FDepthShader::Description() { FRHIGraphicsPipelineDesc d; d.shaderName="HardwareDepth"; d.vertexSource=HardwareRasterShaders::Vertex; d.vertexLayout=MeshLayout(); d.instanceLayout=MeshInstanceLayout(); d.colorFormats=GBufferFormats(); d.depthTest=true; d.depthWrite=true; d.depthCompare=ERHIDepthCompare::Less; d.cullMode=ERHICullMode::Back; d.colorWriteMask.fill(0); return d; }
FRHIGraphicsPipelineDesc FBaseShader::Description() { static const std::string g=SharedLightingShaderSource::BuildHardwareGeometryShader(); FRHIGraphicsPipelineDesc d; d.shaderName="HardwareRaster"; d.vertexSource=HardwareRasterShaders::Vertex; d.geometrySource=g.c_str(); d.fragmentSource=HardwareRasterShaders::Fragment; d.vertexLayout=MeshLayout(); d.instanceLayout=MeshInstanceLayout(); d.colorFormats=GBufferFormats(); d.depthTest=true; d.depthCompare=ERHIDepthCompare::Equal; d.cullMode=ERHICullMode::Back; return d; }
FRHIGraphicsPipelineDesc FLightingShader::Description() { static const std::string f=SharedLightingShaderSource::BuildRasterLightingFragmentShader(); FRHIGraphicsPipelineDesc d; d.shaderName="RasterLighting"; d.vertexSource=RasterLightingShaders::FullscreenVertex; d.fragmentSource=f.c_str(); d.colorFormats={ERHIPixelFormat::RGBA16F}; return d; }
FRHIGraphicsPipelineDesc FReflectionShader::Description() {
    FRHIGraphicsPipelineDesc desc;
    desc.shaderName = "Reflection";
    desc.vertexSource = RasterLightingShaders::FullscreenVertex;
    desc.fragmentSource = RasterLightingShaders::ReflectionFragment;
    desc.colorFormats = {ERHIPixelFormat::RGBA16F};
    desc.blendMode = ERHIBlendMode::Optical;
    desc.colorWriteMask[0] = 0x7; // RGB only; preserve destination alpha.
    return desc;
}
FRHIGraphicsPipelineDesc FPresentShader::Description() { FRHIGraphicsPipelineDesc d; d.shaderName="Present"; d.vertexSource=HybridPresentationShaders::FullscreenVertex; d.fragmentSource=HybridPresentationShaders::PresentationFragment.c_str(); d.colorFormats={ERHIPixelFormat::RGBA8}; return d; }
std::vector<FShaderParameterField> FPresentShader::Fields() { using P=FParameters; return {
    {"uHDRInput",offsetof(P,uHDRInput),EShaderParameterType::Texture},
    {"uExposureEV",offsetof(P,uExposureEV),EShaderParameterType::Float},
    {"uDepthView",offsetof(P,uDepthView),EShaderParameterType::Int},
    {"uCopyOnly",offsetof(P,uCopyOnly),EShaderParameterType::Int},
    {"uEncodeOutput",offsetof(P,uEncodeOutput),EShaderParameterType::Int},
    {"uContrast",offsetof(P,uContrast),EShaderParameterType::Float},
    {"uSaturation",offsetof(P,uSaturation),EShaderParameterType::Float},
    {"uVignetteIntensity",offsetof(P,uVignetteIntensity),EShaderParameterType::Float},
}; }
IMPLEMENT_GLOBAL_SHADER(FPresentShader, HybridPresentationShaders, Graphics)

FRHIGraphicsPipelineDesc FPostProcessBloomShader::Description() {
    auto d = FPresentShader::Description();
    d.shaderName = "PostProcessBloom";
    d.fragmentSource = HybridPresentationShaders::BloomFragment;
    d.colorFormats = {ERHIPixelFormat::RGBA16F};
    return d;
}
std::vector<FShaderParameterField> FPostProcessBloomShader::Fields() {
    using P = FParameters;
    return {
        {"uHDRInput", offsetof(P,uHDRInput), EShaderParameterType::Texture},
        {"uSecondary", offsetof(P,uSecondary), EShaderParameterType::Texture},
        {"uStage", offsetof(P,uStage), EShaderParameterType::Int},
        {"uBloomParams", offsetof(P,uBloomParams), EShaderParameterType::Vec4}
    };
}
IMPLEMENT_GLOBAL_SHADER(FPostProcessBloomShader, HybridPresentationShaders, Graphics)

FRHIGraphicsPipelineDesc FPostProcessFXAAShader::Description() {
    auto d = FPresentShader::Description();
    d.shaderName = "PostProcessFXAA";
    d.fragmentSource = HybridPresentationShaders::FXAAFragment.c_str();
    return d;
}
std::vector<FShaderParameterField> FPostProcessFXAAShader::Fields() {
    using P = FParameters;
    return {
        {"uHDRInput", offsetof(P,uHDRInput), EShaderParameterType::Texture},
        {"uEncodeOutput", offsetof(P,uEncodeOutput), EShaderParameterType::Int}
    };
}
IMPLEMENT_GLOBAL_SHADER(FPostProcessFXAAShader, HybridPresentationShaders, Graphics)

FRHIGraphicsPipelineDesc FPostProcessFilterShader::Description() {
    auto d = FPresentShader::Description();
    d.shaderName = "PostProcessFilter";
    return d;
}
void TShaderPermutationDomain<FPostProcessFilterShader>::Configure(std::uint32_t id, FRHIGraphicsPipelineDesc& desc) {
    desc.fragmentSource = PostProcessFilterShaders::Fragment((id & 7) == 0);
}
std::vector<FShaderParameterField> FPostProcessFilterShader::Fields() {
    return TShaderPermutationDomain<FPostProcessFilterShader>::Fields(0);
}
std::vector<FShaderParameterField> TShaderPermutationDomain<FPostProcessFilterShader>::Fields(std::uint32_t id) {
    using S = FPostProcessFilterShader;
    using P = S::FParameters;
    static_assert(offsetof(P,tonemap) == 0, "Tonemap fields share the Present layout");
    const auto kernel = id & 7;
    std::vector<FShaderParameterField> fields;
    if (!kernel) {
        fields = FPresentShader::Fields();
        fields.push_back({"uBloom",offsetof(P,uBloom),EShaderParameterType::Texture});
        fields.push_back({"uBloomIntensity",offsetof(P,uBloomIntensity),EShaderParameterType::Float});
    } else {
        fields.push_back({"uHDRInput",offsetof(FPresentShader::FParameters,uHDRInput),EShaderParameterType::Texture});
        fields.push_back({"uInputScale",offsetof(P,uInputScale),EShaderParameterType::Float});
        if (kernel != S::Points)
            fields.push_back({"uFilter",offsetof(P,uFilter),EShaderParameterType::Vec4});
        if (kernel == S::Gaussian)
            fields.push_back({"uOriginal",offsetof(P,uOriginal),EShaderParameterType::Texture});
    }
    fields.push_back({"uEyeAdaptation",offsetof(P,uEyeAdaptation),EShaderParameterType::Texture,1,true});
    fields.push_back({"uAutoExposure",offsetof(P,uAutoExposure),EShaderParameterType::Int,1,true});
    fields.push_back({"uSplit",offsetof(P,uSplit),EShaderParameterType::IVec2});
    fields.push_back({"uPoints",offsetof(P,uPoints),EShaderParameterType::Vec3Array,
                      ((id & S::LongList) ? S::MaxCount : S::InlineCount) / 4 * 3});
    return fields;
}
IMPLEMENT_GLOBAL_SHADER(FPostProcessFilterShader, PostProcessFilterShaders, Graphics)

std::vector<FShaderParameterField> FDepthShader::Fields() { using P=FParameters; return {
    {"uViewProjection",offsetof(P,uViewProjection),EShaderParameterType::Mat4},
}; }
IMPLEMENT_GLOBAL_SHADER(FDepthShader, HardwareRasterShaders::Vertex, Vertex)
std::vector<FShaderParameterField> FBaseShader::Fields() { using P=FParameters; return {
    {"uViewProjection",offsetof(P,uViewProjection),EShaderParameterType::Mat4},
    {"uHasDiffuseTexture",offsetof(P,uHasDiffuseTexture),EShaderParameterType::Int},
    {"uRepeatDiffuseTexture",offsetof(P,uRepeatDiffuseTexture),EShaderParameterType::Int},
    {"uDiffuseTexture",offsetof(P,uDiffuseTexture),EShaderParameterType::Texture},
    {"uHasNormalTexture",offsetof(P,uHasNormalTexture),EShaderParameterType::Int},
    {"uHasORMTexture",offsetof(P,uHasORMTexture),EShaderParameterType::Int},
    {"uHasEmissiveTexture",offsetof(P,uHasEmissiveTexture),EShaderParameterType::Int},
    {"uNormalTexture",offsetof(P,uNormalTexture),EShaderParameterType::Texture},
    {"uORMTexture",offsetof(P,uORMTexture),EShaderParameterType::Texture},
    {"uEmissiveTexture",offsetof(P,uEmissiveTexture),EShaderParameterType::Texture},
}; }
IMPLEMENT_GLOBAL_SHADER(FBaseShader, HardwareRasterShaders, Graphics)
std::vector<FShaderParameterField> FLightingShader::Fields() { using P=FParameters; std::vector<FShaderParameterField> fields = {
    {"uPositionCoverage",offsetof(P,uPositionCoverage),EShaderParameterType::Texture},
    {"uGeometricNormal",offsetof(P,uGeometricNormal),EShaderParameterType::Texture},
    {"uShadingNormal",offsetof(P,uShadingNormal),EShaderParameterType::Texture},
    {"uBaseColorRoughness",offsetof(P,uBaseColorRoughness),EShaderParameterType::Texture},
    {"uMaterialProperties",offsetof(P,uMaterialProperties),EShaderParameterType::Texture},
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
    {"uDirectionalLightBase",offsetof(P,uDirectionalLightBase),EShaderParameterType::Int,1,true},
    {"uDirectionalLightCount",offsetof(P,uDirectionalLightCount),EShaderParameterType::Int,1,true},
    {"uProjectSun",offsetof(P,uProjectSun),EShaderParameterType::Int,1,true},
    {"uPointLightCount",offsetof(P,uPointLightCount),EShaderParameterType::Int},
    {"uPointLightRadii",offsetof(P,uPointLightRadii),EShaderParameterType::Vec3Array,16},
    {"uPointLightPositions",offsetof(P,uPointLightPositions),EShaderParameterType::Vec3Array,16},
    {"uPointLightSources",offsetof(P,uPointLightSources),EShaderParameterType::Vec3Array,16},
    {"uShadowMask",offsetof(P,uShadowMask),EShaderParameterType::Texture},
    {"uGIRadiance",offsetof(P,uGIRadiance),EShaderParameterType::Texture},
    {"uShadowMaskMode",offsetof(P,uShadowMaskMode),EShaderParameterType::Int},
}; AppendShadowFields(fields,offsetof(P,shadow)); return fields; }
IMPLEMENT_GLOBAL_SHADER(FLightingShader, RasterLightingShaders, Graphics)
std::vector<FShaderParameterField> TShaderPermutationDomain<FLightingShader>::Fields(std::uint32_t id) {
    auto fields = FLightingShader::Fields();
    if (id & Pbr)
        fields.push_back({"uRayReflectionStrength",offsetof(FLightingShader::FParameters,uRayReflectionStrength),EShaderParameterType::Float});
    if ((id & Pbr) && (id & Indirect)) {
        using P = FLightingShader::FParameters;
        fields.push_back({"uHasIBL", offsetof(P, uHasIBL), EShaderParameterType::Int});
        fields.push_back({"uIrradiance", offsetof(P, uIrradiance), EShaderParameterType::Texture});
        fields.push_back({"uPrefilteredEnvironment", offsetof(P, uPrefilteredEnvironment), EShaderParameterType::Texture});
        fields.push_back({"uBRDFLUT", offsetof(P, uBRDFLUT), EShaderParameterType::Texture});
    }
    if ((id & ~Pbr) != IndirectWithGI) {
        fields.erase(std::remove_if(fields.begin(), fields.end(), [](const FShaderParameterField& field) {
            return std::strcmp(field.name, "uGIRadiance") == 0;
        }), fields.end());
    }
    return fields;
}

std::vector<FShaderParameterField> FReflectionShader::Fields() { using P=FParameters; return {
    {"uPositionCoverage",offsetof(P,uPositionCoverage),EShaderParameterType::Texture},
    {"uEmissive",offsetof(P,uEmissive),EShaderParameterType::Texture},
    {"uOpticalContribution",offsetof(P,uOpticalContribution),EShaderParameterType::Texture},
}; }
IMPLEMENT_GLOBAL_SHADER(FReflectionShader, RasterLightingShaders, Graphics)

namespace {
const char* ForwardSkyFunctions = R"GLSL(
vec3 forwardSky(vec3 direction) {
 if (!uHasSky) { float k=pow(clamp(direction.y*0.5+0.5,0.0,1.0),max(uSkyExponent,0.01)); return mix(uSkyHorizon,uSkyZenith,k); }
 vec3 d=normalize(direction); float u=atan(d.z,d.x)*0.1591549431+0.5; float v=asin(clamp(d.y,-1.0,1.0))*0.3183098862+0.5;
 return texture(uSky,vec2(u,v)).rgb;
}
)GLSL";
const std::string& ForwardFragment() {
 static const std::string text=[] {
  std::string f=R"GLSL(#version 330 core
in GS_OUT {
    vec3 worldPosition; vec3 shadingNormal; vec2 uv; flat vec3 geometricNormal;
    vec3 vertexDiffuseIrradiance; vec3 vertexSpecular; flat vec3 faceDiffuseIrradiance; flat vec3 faceSpecular;
    flat uvec2 identities; flat vec4 albedoShininess; flat vec4 ambientMirror; flat vec4 specularTilingX; flat vec4 emissiveTilingY;
} fsIn;
layout(location=0) out vec4 oHDR;
uniform int uShadingModel;
uniform bool uHasDiffuseTexture; uniform bool uRepeatDiffuseTexture; uniform sampler2D uDiffuseTexture;
uniform sampler2D uSky;
uniform bool uHasSky;
uniform vec3 uEnvironmentTint;
uniform vec3 uSkyHorizon;
uniform vec3 uSkyZenith;
uniform float uSkyExponent;
uniform float uAmbientStrength;
)GLSL"; f+=ForwardSkyFunctions;
  f+=R"GLSL(
void main() {
 vec3 baseColorTexel=vec3(1.0);
 if (uHasDiffuseTexture) { vec2 tiled=fsIn.uv*vec2(fsIn.specularTilingX.a,fsIn.emissiveTilingY.a); vec2 addressed=uRepeatDiffuseTexture ? fract(tiled) : clamp(tiled,0.0,1.0); baseColorTexel=texture(uDiffuseTexture,addressed).rgb; }
 vec3 geometric=normalize(fsIn.geometricNormal);
 vec3 shading=normalize(fsIn.shadingNormal);
 if (uShadingModel==0) shading=geometric;
 vec3 diffuseIrradiance=uShadingModel==0 ? fsIn.faceDiffuseIrradiance : fsIn.vertexDiffuseIrradiance;
 vec3 specularRadiance=uShadingModel==0 ? fsIn.faceSpecular : fsIn.vertexSpecular;
 vec3 direct=(fsIn.albedoShininess.rgb*baseColorTexel)*diffuseIrradiance+specularRadiance;
 vec3 ambient=(fsIn.ambientMirror.rgb*baseColorTexel)*forwardSky(normalize(shading))*uEnvironmentTint*(0.5*uAmbientStrength);
 vec3 emissive=fsIn.emissiveTilingY.rgb;
 oHDR=vec4(emissive+(ambient+direct+vec3(0.0)),1.0);
}
)GLSL"; return f;
 }(); return text;
}
const std::string& ForwardBackgroundFragment() {
 static const std::string text=[] { std::string f=R"GLSL(#version 330 core
in vec2 vUV; layout(location=0) out vec4 oHDR;
uniform sampler2D uSky; uniform sampler2D uDepth; uniform bool uHasSky; uniform bool uDepthView;
uniform vec3 uCameraRight; uniform vec3 uCameraUp; uniform vec3 uCameraBackward; uniform vec4 uFrustum; uniform float uNearDistance;
uniform vec3 uSkyHorizon; uniform vec3 uSkyZenith; uniform float uSkyExponent;
)GLSL"; f+=ForwardSkyFunctions; f+=R"GLSL(
void main() {
 if (uDepthView) { float value=clamp(1.0-texture(uDepth,vUV).r,0.0,1.0); oHDR=vec4(vec3(value),1.0); return; }
 float x=mix(uFrustum.x,uFrustum.y,vUV.x); float y=mix(uFrustum.z,uFrustum.w,vUV.y);
 vec3 ray=uNearDistance<0.0 ? -uCameraBackward : normalize(-uNearDistance*uCameraBackward+x*uCameraRight+y*uCameraUp); oHDR=vec4(forwardSky(ray),1.0);
}
)GLSL"; return f; }(); return text;
}
}
FRHIGraphicsPipelineDesc FForwardShader::Description() {
 static const std::string vertex=[] {
  std::string source=HardwareRasterShaders::Vertex;
  source.insert(source.find('\n')+1,"#define FORWARD_SHADING\n");
  return source;
 }();
 static const std::string geometry=[] {
  std::string source=SharedLightingShaderSource::BuildHardwareGeometryShader();
  source.insert(source.find('\n')+1,"#define FORWARD_SHADING\n");
  const std::string marker="void directAt(";
  const auto markerPosition=source.find(marker);
  if (markerPosition==std::string::npos) throw std::runtime_error("Forward geometry shader is missing directAt");
  source.insert(markerPosition,SharedLightingShaderSource::PointShadowFunctions());
  const auto replaceRequired=[&source](const std::string& from,const std::string& to) {
   const auto position=source.find(from);
   if (position==std::string::npos) throw std::runtime_error("Forward geometry shader is missing lighting accumulation: "+from);
   source.replace(position,from.size(),to);
  };
  const std::string diffuse="        diffuseIrradiance += diffuse;";
  replaceRequired(diffuse,"        float visibility = i == uShadowLightIndex ? pointShadow(position, shadowNormal) : 1.0;\n        diffuseIrradiance += diffuse * visibility;");
  const std::string specular="        specularRadiance += specular;";
  replaceRequired(specular,"        specularRadiance += specular * visibility;");
  return source;
 }();
 auto d=FBaseShader::Description(); d.shaderName="HardwareForward"; d.vertexSource=vertex.c_str(); d.geometrySource=geometry.c_str(); d.fragmentSource=ForwardFragment().c_str(); d.colorFormats={ERHIPixelFormat::RGBA16F}; return d;
}
std::vector<FShaderParameterField> FForwardShader::Fields() {
 auto f=FBaseShader::Fields();
 for(auto& e:f) e.offset+=offsetof(FParameters,base);
 f.push_back({"uShadingModel",offsetof(FParameters,uShadingModel),EShaderParameterType::Int});
 f.push_back({"uDirectionalLightBase",offsetof(FParameters,uDirectionalLightBase),EShaderParameterType::Int,1,true});
 f.push_back({"uDirectionalLightCount",offsetof(FParameters,uDirectionalLightCount),EShaderParameterType::Int,1,true});
 f.push_back({"uPointLightCount",offsetof(FParameters,uPointLightCount),EShaderParameterType::Int});
 f.push_back({"uPointLightRadii",offsetof(FParameters,uPointLightRadii),EShaderParameterType::Vec3Array,16});
 f.push_back({"uPointLightPositions",offsetof(FParameters,uPointLightPositions),EShaderParameterType::Vec3Array,16});
 f.push_back({"uPointLightSources",offsetof(FParameters,uPointLightSources),EShaderParameterType::Vec3Array,16});
 f.push_back({"uEye",offsetof(FParameters,uEye),EShaderParameterType::Vec3});
 f.push_back({"uCameraBackward",offsetof(FParameters,uCameraBackward),EShaderParameterType::Vec3,1,true});
 f.push_back({"uOrthographic",offsetof(FParameters,uOrthographic),EShaderParameterType::Int,1,true});
 f.push_back({"uSky",offsetof(FParameters,uSky),EShaderParameterType::Texture});
 f.push_back({"uHasSky",offsetof(FParameters,uHasSky),EShaderParameterType::Int});
 f.push_back({"uEnvironmentTint",offsetof(FParameters,uEnvironmentTint),EShaderParameterType::Vec3});
 f.push_back({"uSkyHorizon",offsetof(FParameters,uSkyHorizon),EShaderParameterType::Vec3});
 f.push_back({"uSkyZenith",offsetof(FParameters,uSkyZenith),EShaderParameterType::Vec3});
 f.push_back({"uSkyExponent",offsetof(FParameters,uSkyExponent),EShaderParameterType::Float});
 f.push_back({"uAmbientStrength",offsetof(FParameters,uAmbientStrength),EShaderParameterType::Float});
 AppendShadowFields(f,offsetof(FParameters,shadow)); return f;
}
std::vector<FShaderParameterField> FForwardShader::TranslucencyFields(bool pbr) {
    auto fields = Fields();
    // The fragment shader selects its BxDF at compile time.
    fields.erase(std::remove_if(fields.begin(), fields.end(), [](const FShaderParameterField& field) {
        return std::strcmp(field.name, "uShadingModel") == 0;
    }), fields.end());
    if (pbr) {
        using P = FParameters;
        fields.push_back({"uHasIBL", offsetof(P, uHasIBL), EShaderParameterType::Int});
        fields.push_back({"uIrradiance", offsetof(P, uIrradiance), EShaderParameterType::Texture});
        fields.push_back({"uPrefilteredEnvironment", offsetof(P, uPrefilteredEnvironment), EShaderParameterType::Texture});
        fields.push_back({"uBRDFLUT", offsetof(P, uBRDFLUT), EShaderParameterType::Texture});
    }
    return fields;
}
IMPLEMENT_GLOBAL_SHADER(FForwardShader, ForwardFragment, Graphics)
FRHIGraphicsPipelineDesc FForwardBackgroundShader::Description() { FRHIGraphicsPipelineDesc d; d.shaderName="ForwardBackground"; d.vertexSource=RasterLightingShaders::FullscreenVertex; d.fragmentSource=ForwardBackgroundFragment().c_str(); d.colorFormats={ERHIPixelFormat::RGBA16F}; return d; }
std::vector<FShaderParameterField> FForwardBackgroundShader::Fields() { using P=FParameters; return {
 {"uSky",offsetof(P,uSky),EShaderParameterType::Texture}, {"uDepth",offsetof(P,uDepth),EShaderParameterType::Texture},
 {"uHasSky",offsetof(P,uHasSky),EShaderParameterType::Int}, {"uDepthView",offsetof(P,uDepthView),EShaderParameterType::Int},
 {"uCameraRight",offsetof(P,uCameraRight),EShaderParameterType::Vec3}, {"uCameraUp",offsetof(P,uCameraUp),EShaderParameterType::Vec3},
 {"uCameraBackward",offsetof(P,uCameraBackward),EShaderParameterType::Vec3}, {"uFrustum",offsetof(P,uFrustum),EShaderParameterType::Vec4},
 {"uNearDistance",offsetof(P,uNearDistance),EShaderParameterType::Float}, {"uSkyHorizon",offsetof(P,uSkyHorizon),EShaderParameterType::Vec3},
 {"uSkyZenith",offsetof(P,uSkyZenith),EShaderParameterType::Vec3}, {"uSkyExponent",offsetof(P,uSkyExponent),EShaderParameterType::Float},
}; }
IMPLEMENT_GLOBAL_SHADER(FForwardBackgroundShader, ForwardBackgroundFragment, Fragment)

FRHIGraphicsPipelineDesc FEditorGridShader::Description() {
    static const char* fragment = R"GLSL(#version 330 core
in vec2 vUV;
layout(location=0) out vec4 oHDR;
uniform mat4 uViewProjection;
uniform vec3 uEye;
uniform vec3 uCameraRight;
uniform vec3 uCameraUp;
uniform vec3 uCameraBackward;
uniform vec4 uFrustum;
uniform float uNearDistance;

vec2 lineDistance(vec2 worldXZ, float spacing)
{
    return abs(fract(worldXZ / spacing + 0.5) - 0.5) * spacing;
}

float lineCoverage(float pixelDistance)
{
    return 1.0 - smoothstep(0.35, 1.15, pixelDistance);
}

void main()
{
    // Depth 1 fails the Less test even where SceneDepth is clear.
    gl_FragDepth = 1.0;
    oHDR = vec4(0.0);
    float x = mix(uFrustum.x, uFrustum.y, vUV.x);
    float y = mix(uFrustum.z, uFrustum.w, vUV.y);
    bool ortho = uNearDistance < 0.0;
    vec3 origin = ortho ? uEye + x * uCameraRight + y * uCameraUp : uEye;
    vec3 ray = ortho ? -uCameraBackward : normalize(-uNearDistance * uCameraBackward + x * uCameraRight + y * uCameraUp);

    float maxDistance = ortho ? max(1000.0, abs(origin.y) * 2.0 + 1.0) : 90.0;
    float rayY = (ray.y < 0.0 ? -1.0 : 1.0) * max(abs(ray.y), 0.0001);
    float distanceToGrid = -origin.y / rayY;
    vec3 hit = origin + clamp(distanceToGrid, 0.0, maxDistance) * ray;
    hit.y = 0.0;
    vec2 footprint = max(fwidth(hit.xz), vec2(0.0001));
    if (abs(ray.y) < 0.0001 || distanceToGrid <= 0.0 || distanceToGrid >= maxDistance)
        return;

    vec4 clip = uViewProjection * vec4(hit, 1.0);
    if (clip.w <= 0.0)
        return;
    float depth = clip.z / clip.w * 0.5 + 0.5;
    if (depth < 0.0 || depth > 1.0)
        return;

    vec2 minor = lineDistance(hit.xz, 1.0) / footprint;
    vec2 major = lineDistance(hit.xz, 10.0) / footprint;
    vec2 axes = abs(hit.xz) / footprint;
    float minorAlpha = 0.26 * lineCoverage(min(minor.x, minor.y));
    float majorAlpha = 0.44 * lineCoverage(min(major.x, major.y) / 1.35);
    float xAlpha = 0.68 * lineCoverage(axes.y / 1.5);
    float zAlpha = 0.68 * lineCoverage(axes.x / 1.5);
    float fade = (ortho ? 1.0 : (1.0 - smoothstep(20.0, maxDistance, distanceToGrid)))
        * smoothstep(0.015, 0.14, abs(ray.y));
    float alpha = max(max(minorAlpha, majorAlpha), max(xAlpha, zAlpha)) * fade;
    if (alpha <= 0.0)
        return;

    vec3 color = mix(vec3(0.045, 0.052, 0.065), vec3(0.095, 0.11, 0.135), majorAlpha / 0.44);
    color = mix(color, vec3(0.43, 0.065, 0.052), xAlpha / 0.68);
    color = mix(color, vec3(0.039, 0.12, 0.53), zAlpha / 0.68);
    gl_FragDepth = depth;
    oHDR = vec4(color, alpha);
}
)GLSL";
    FRHIGraphicsPipelineDesc desc;
    desc.shaderName = "EditorGrid";
    desc.vertexSource = RasterLightingShaders::FullscreenVertex;
    desc.fragmentSource = fragment;
    desc.colorFormats = {ERHIPixelFormat::RGBA16F};
    desc.depthTest = true;
    desc.depthWrite = false;
    desc.depthCompare = ERHIDepthCompare::Less;
    desc.blendMode = ERHIBlendMode::AlphaBlend;
    return desc;
}

std::vector<FShaderParameterField> FEditorGridShader::Fields() {
    using P = FParameters;
    return {
        {"uViewProjection", offsetof(P, uViewProjection), EShaderParameterType::Mat4},
        {"uEye", offsetof(P, uEye), EShaderParameterType::Vec3},
        {"uCameraRight", offsetof(P, uCameraRight), EShaderParameterType::Vec3},
        {"uCameraUp", offsetof(P, uCameraUp), EShaderParameterType::Vec3},
        {"uCameraBackward", offsetof(P, uCameraBackward), EShaderParameterType::Vec3},
        {"uFrustum", offsetof(P, uFrustum), EShaderParameterType::Vec4},
        {"uNearDistance", offsetof(P, uNearDistance), EShaderParameterType::Float},
    };
}
IMPLEMENT_GLOBAL_SHADER(FEditorGridShader, EditorGrid, Fragment)
