#pragma once

// Leave the GL 3.3 shader strings untouched for ordinary draws.
namespace DisplacementShaders
{
#define TESS_CODE(code) #code
inline constexpr const char* Control = R"GLSL(#version 400 core
layout(vertices = 3) out;
in VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec2 uv; flat uvec2 identities; flat vec4 albedoShininess; flat vec4 ambientMirror; flat vec4 specularTilingX; flat vec4 emissiveTilingY; vec4 displacementNormal; vec2 displacementUV; vec4 edgeUV; } vsIn[];
out CONTROL { vec3 worldPosition; vec3 shadingNormal; vec2 uv; flat uvec2 identities; flat vec4 albedoShininess; flat vec4 ambientMirror; flat vec4 specularTilingX; flat vec4 emissiveTilingY; vec4 displacementNormal; vec2 displacementUV; vec4 edgeUV; } cp[];
patch out vec3 patchPixels;
uniform mat4 uViewProjection;
uniform mat4 uLevelProjection;
uniform vec4 uLevelEye;
uniform vec4 uPatchViewport;
uniform vec4 uDisplacement;
vec3 receiverPosition(int vertex) { return vsIn[vertex].worldPosition; }
vec4 receiverClip(int vertex)
{
    return uLevelProjection * vec4(vsIn[vertex].worldPosition, 1.0);
}
)GLSL"
#include "../../../Shaders/Vulkan/Include/PatchLevels.glsl"
R"GLSL(
void main()
{
    int i = gl_InvocationID;
    gl_out[gl_InvocationID].gl_Position = gl_in[i].gl_Position;
    cp[gl_InvocationID].worldPosition = vsIn[i].worldPosition;
    cp[gl_InvocationID].shadingNormal = vsIn[i].shadingNormal;
    cp[gl_InvocationID].uv = vsIn[i].uv;
    cp[gl_InvocationID].displacementNormal = vsIn[i].displacementNormal;
    cp[gl_InvocationID].displacementUV = vsIn[i].displacementUV;
    cp[gl_InvocationID].edgeUV = vsIn[i].edgeUV;
    cp[gl_InvocationID].identities = vsIn[i].identities;
    cp[gl_InvocationID].albedoShininess = vsIn[i].albedoShininess;
    cp[gl_InvocationID].ambientMirror = vsIn[i].ambientMirror;
    cp[gl_InvocationID].specularTilingX = vsIn[i].specularTilingX;
    cp[gl_InvocationID].emissiveTilingY = vsIn[i].emissiveTilingY;
    if (i == 0) patchLevels();
}
)GLSL";
inline constexpr const char* Evaluation = R"GLSL(#version 400 core
layout(triangles, fractional_even_spacing, ccw) in;
invariant gl_Position;
in CONTROL { vec3 worldPosition; vec3 shadingNormal; vec2 uv; flat uvec2 identities; flat vec4 albedoShininess; flat vec4 ambientMirror; flat vec4 specularTilingX; flat vec4 emissiveTilingY; vec4 displacementNormal; vec2 displacementUV; vec4 edgeUV; } cp[];
patch in vec3 patchPixels;
out VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec2 uv; flat uvec2 identities; flat vec4 albedoShininess; flat vec4 ambientMirror; flat vec4 specularTilingX; flat vec4 emissiveTilingY; } vsOut;
uniform mat4 uViewProjection;
uniform vec4 uDisplacement;
uniform sampler2D uDisplacementTexture;
)GLSL"
#include "../../../Shaders/Vulkan/Include/Displace.glsl"
R"GLSL(
void main()
{
    evaluatePosition(vec2(cp[0].specularTilingX.w, cp[0].emissiveTilingY.w));
    vsOut.identities = cp[0].identities;
    vsOut.albedoShininess = cp[0].albedoShininess;
    vsOut.ambientMirror = cp[0].ambientMirror;
    vsOut.specularTilingX = cp[0].specularTilingX;
    vsOut.emissiveTilingY = cp[0].emissiveTilingY;
}
)GLSL";
#undef TESS_CODE
}
