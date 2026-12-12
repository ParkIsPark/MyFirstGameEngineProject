#version 450
layout(location = 0) in GS_OUT {
    vec3 worldPosition;
    vec3 shadingNormal;
    vec2 uv;
    flat vec3 geometricNormal;
    flat uvec2 identities;
    flat vec4 baseColorRoughness;
    flat vec4 metallicMicroOcclusionAOOpacity;
    flat vec4 emissiveTilingX;
    flat vec4 tilingY;
} fsIn;
layout(location = 0) out vec4 oPositionCoverage;
layout(location = 1) out vec4 oGeometricNormal;
layout(location = 2) out vec4 oShadingNormal;
layout(location = 3) out vec4 oBaseColorRoughness;
layout(location = 4) out vec4 oMaterialProperties;
layout(location = 5) out uvec2 oIdentity;
layout(location = 6) out vec4 oPrecomputedLighting;
layout(location = 7) out vec4 oEmissive;
layout(std140) uniform FSParams { int uHasDiffuseTexture; int uRepeatDiffuseTexture; } fsParams;
uniform sampler2D uDiffuseTexture;
void main()
{
    vec3 baseColor = fsIn.baseColorRoughness.rgb;
    if (fsParams.uHasDiffuseTexture != 0)
    {
        vec2 tiled = fsIn.uv * vec2(fsIn.emissiveTilingX.a, fsIn.tilingY.x);
        vec2 addressed = fsParams.uRepeatDiffuseTexture != 0 ? fract(tiled) : clamp(tiled, 0.0, 1.0);
        baseColor *= texture(uDiffuseTexture, addressed).rgb;
    }
    oPositionCoverage = vec4(fsIn.worldPosition, 1.0);
    oGeometricNormal = vec4(normalize(fsIn.geometricNormal), fsIn.metallicMicroOcclusionAOOpacity.z);
    oShadingNormal = vec4(normalize(fsIn.shadingNormal), fsIn.metallicMicroOcclusionAOOpacity.y);
    oBaseColorRoughness = vec4(baseColor, fsIn.baseColorRoughness.a);
    oMaterialProperties = vec4(fsIn.metallicMicroOcclusionAOOpacity.x, 0.0, 0.0, 0.0);
    oIdentity = fsIn.identities;
    oPrecomputedLighting = vec4(0.0);
    oEmissive = vec4(fsIn.emissiveTilingX.rgb, 0.0);
}
