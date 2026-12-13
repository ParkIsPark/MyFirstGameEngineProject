#version 450
#extension GL_GOOGLE_include_directive : require
#define TESS_CODE(code) code
layout(vertices = 3) out;
layout(location = 0) in VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec4 tangent; vec2 uv; flat uvec2 identities; flat vec4 baseColorRoughness; flat vec4 metallicMicroOcclusionAOOpacity; flat vec4 emissiveTilingX; flat vec4 tilingY; vec4 displacementNormal; vec2 displacementUV; vec4 edgeUV; } vsIn[];
layout(location = 0) out CONTROL { vec3 worldPosition; vec3 shadingNormal; vec4 tangent; vec2 uv; flat uvec2 identities; flat vec4 baseColorRoughness; flat vec4 metallicMicroOcclusionAOOpacity; flat vec4 emissiveTilingX; flat vec4 tilingY; vec4 displacementNormal; vec2 displacementUV; vec4 edgeUV; } cp[];
layout(location = 12) patch out vec3 patchPixels;
layout(std140) uniform ControlParams { mat4 uLevelProjection; mat4 uViewProjection; vec4 uPatchViewport; vec4 uDisplacement; vec4 uLevelEye; };
vec3 receiverPosition(int vertex) { return vsIn[vertex].worldPosition; }
vec4 receiverClip(int vertex)
{
    return uLevelProjection * vec4(vsIn[vertex].worldPosition, 1.0);
}
#include "PatchLevels.glsl"
void main()
{
    int i = gl_InvocationID;
    gl_out[gl_InvocationID].gl_Position = gl_in[i].gl_Position;
    cp[gl_InvocationID].worldPosition = vsIn[i].worldPosition;
    cp[gl_InvocationID].shadingNormal = vsIn[i].shadingNormal;
    cp[gl_InvocationID].tangent = vsIn[i].tangent;
    cp[gl_InvocationID].uv = vsIn[i].uv;
    cp[gl_InvocationID].displacementNormal = vsIn[i].displacementNormal;
    cp[gl_InvocationID].displacementUV = vsIn[i].displacementUV;
    cp[gl_InvocationID].edgeUV = vsIn[i].edgeUV;
    cp[gl_InvocationID].identities = vsIn[i].identities;
    cp[gl_InvocationID].baseColorRoughness = vsIn[i].baseColorRoughness;
    cp[gl_InvocationID].metallicMicroOcclusionAOOpacity = vsIn[i].metallicMicroOcclusionAOOpacity;
    cp[gl_InvocationID].emissiveTilingX = vsIn[i].emissiveTilingX;
    cp[gl_InvocationID].tilingY = vsIn[i].tilingY;
    if (i == 0) patchLevels();
}
