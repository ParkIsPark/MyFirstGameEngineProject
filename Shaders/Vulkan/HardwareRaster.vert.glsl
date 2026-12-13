#version 450
invariant gl_Position;
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
#ifdef TESSELLATED
layout(location = 2) in vec4 aUV;
layout(location = 3) in mat3x4 aModelRows;
layout(location = 6) in vec3 aDisplacementNormal;
#else
layout(location = 2) in vec2 aUV;
layout(location = 3) in mat4 aModel;
#endif
layout(location = 7) in mat3 aNormalTransform;
layout(location = 10) in uvec2 aIdentities;
layout(location = 11) in vec4 aBaseColorRoughness;
layout(location = 12) in vec4 aMetallicMicroOcclusionAOOpacity;
layout(location = 13) in vec4 aEmissiveTilingX;
layout(location = 14) in vec4 aTilingY;
layout(location = 15) in vec4 aTangent;
layout(std140) uniform VSParams { mat4 uViewProjection; };
layout(location = 0) out VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec4 tangent; vec2 uv; flat uvec2 identities; flat vec4 baseColorRoughness; flat vec4 metallicMicroOcclusionAOOpacity; flat vec4 emissiveTilingX; flat vec4 tilingY;
#ifdef TESSELLATED
    vec3 displacementNormal;
    vec2 displacementUV;
#endif
} vsOut;
void main()
{
#ifdef TESSELLATED
    mat4 aModel = transpose(mat4(aModelRows[0], aModelRows[1], aModelRows[2], vec4(0,0,0,1)));
    vsOut.displacementNormal = aNormalTransform * aDisplacementNormal;
    vsOut.displacementUV = aUV.zw;
#endif
    vec4 world = aModel * vec4(aPosition, 1.0);
    vsOut.worldPosition = world.xyz;
    vsOut.shadingNormal = aNormalTransform * aNormal;
    vsOut.tangent = vec4(mat3(aModel) * aTangent.xyz, aTangent.w * sign(determinant(mat3(aModel))));
    vsOut.uv = aUV.xy;
    vsOut.identities = aIdentities;
    vsOut.baseColorRoughness = aBaseColorRoughness;
    vsOut.metallicMicroOcclusionAOOpacity = aMetallicMicroOcclusionAOOpacity;
    vsOut.emissiveTilingX = aEmissiveTilingX;
    vsOut.tilingY = aTilingY;
    gl_Position = uViewProjection * world;
}
