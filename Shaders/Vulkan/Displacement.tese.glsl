#version 450
#extension GL_GOOGLE_include_directive : require
#define TESS_CODE(code) code
// Vulkan's default upper-left tessellation domain reverses GL's winding.
layout(triangles, fractional_even_spacing, cw) in;
invariant gl_Position;
layout(location = 0) in CONTROL { vec3 worldPosition; vec3 shadingNormal; vec4 tangent; vec2 uv; flat uvec2 identities; flat vec4 baseColorRoughness; flat vec4 metallicMicroOcclusionAOOpacity; flat vec4 emissiveTilingX; flat vec4 tilingY; vec4 displacementNormal; vec2 displacementUV; vec4 edgeUV; } cp[];
layout(location = 12) patch in vec3 patchPixels;
layout(location = 0) out VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec4 tangent; vec2 uv; flat uvec2 identities; flat vec4 baseColorRoughness; flat vec4 metallicMicroOcclusionAOOpacity; flat vec4 emissiveTilingX; flat vec4 tilingY; } vsOut;
layout(std140) uniform EvaluationParams { mat4 uViewProjection; vec4 uDisplacement; };
uniform sampler2D uDisplacementTexture;
#include "Displace.glsl"
void main()
{
    evaluatePosition(vec2(cp[0].emissiveTilingX.w, cp[0].tilingY.x));
    vsOut.tangent = gl_TessCoord.x * cp[0].tangent + gl_TessCoord.y * cp[1].tangent + gl_TessCoord.z * cp[2].tangent;
    vsOut.identities = cp[0].identities;
    vsOut.baseColorRoughness = cp[0].baseColorRoughness;
    vsOut.metallicMicroOcclusionAOOpacity = cp[0].metallicMicroOcclusionAOOpacity;
    vsOut.emissiveTilingX = cp[0].emissiveTilingX;
    vsOut.tilingY = cp[0].tilingY;
    vsOut.tilingY.y = abs(uDisplacement.x); // World-space height range for receiver bias.
}
