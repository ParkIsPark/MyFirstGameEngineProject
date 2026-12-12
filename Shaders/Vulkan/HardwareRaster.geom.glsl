#version 450
#extension GL_GOOGLE_include_directive : require
#include "ShadingModels.glsl"
invariant gl_Position;
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) in VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec4 tangent; vec2 uv; flat uvec2 identities; flat vec4 baseColorRoughness; flat vec4 metallicMicroOcclusionAOOpacity; flat vec4 emissiveTilingX; flat vec4 tilingY; } gsIn[];
layout(location = 0) out GS_OUT {
    vec3 worldPosition;
    vec3 shadingNormal;
    vec4 tangent;
    vec2 uv;
    flat vec3 geometricNormal;
    flat uvec2 identities;
    flat vec4 baseColorRoughness;
    flat vec4 metallicMicroOcclusionAOOpacity;
    flat vec4 emissiveTilingX;
    flat vec4 tilingY;
} gsOut;

void main()
{
    vec3 edge0 = gsIn[1].worldPosition - gsIn[0].worldPosition;
    vec3 edge1 = gsIn[2].worldPosition - gsIn[0].worldPosition;
    vec3 geometric = normalize(cross(edge0, edge1));
    vec3 reference = normalize(gsIn[0].shadingNormal) + normalize(gsIn[1].shadingNormal) + normalize(gsIn[2].shadingNormal);
    if (dot(geometric, reference) < 0.0) geometric = -geometric;
    for (int vertex = 0; vertex < 3; ++vertex)
    {
        gl_Position = gl_in[vertex].gl_Position;
        gsOut.worldPosition = gsIn[vertex].worldPosition;
        gsOut.shadingNormal = normalize(gsIn[vertex].shadingNormal);
        gsOut.tangent = gsIn[vertex].tangent;
        gsOut.uv = gsIn[vertex].uv;
        gsOut.identities = gsIn[vertex].identities;
        gsOut.baseColorRoughness = gsIn[vertex].baseColorRoughness;
        gsOut.metallicMicroOcclusionAOOpacity = gsIn[vertex].metallicMicroOcclusionAOOpacity;
        gsOut.emissiveTilingX = gsIn[vertex].emissiveTilingX;
        gsOut.tilingY = gsIn[vertex].tilingY;
        gsOut.geometricNormal = geometric;
        EmitVertex();
    }
    EndPrimitive();
}
