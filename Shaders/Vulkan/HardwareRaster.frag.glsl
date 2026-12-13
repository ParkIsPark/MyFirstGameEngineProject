#version 450
layout(location = 0) in GS_OUT {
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
} fsIn;
#ifdef FORWARD_TRANSLUCENCY
#extension GL_GOOGLE_include_directive : require
#include "Translucency.glsl"
#else
layout(location = 0) out vec4 oPositionCoverage;
layout(location = 1) out vec4 oGeometricNormal;
layout(location = 2) out vec4 oShadingNormal;
layout(location = 3) out vec4 oBaseColorRoughness;
layout(location = 4) out vec4 oMaterialProperties;
layout(location = 5) out uvec2 oIdentity;
layout(location = 6) out vec4 oPrecomputedLighting;
layout(location = 7) out vec4 oEmissive;
#endif
layout(std140) uniform FSParams { int uHasDiffuseTexture; int uRepeatDiffuseTexture; int uHasNormalTexture; int uHasORMTexture; int uHasEmissiveTexture; } fsParams;
uniform sampler2D uDiffuseTexture;
uniform sampler2D uNormalTexture;
uniform sampler2D uORMTexture;
uniform sampler2D uEmissiveTexture;
void main()
{
    vec2 tiled = fsIn.uv * vec2(fsIn.emissiveTilingX.a, fsIn.tilingY.x);
    vec2 addressed = fsParams.uRepeatDiffuseTexture != 0 ? fract(tiled) : clamp(tiled, 0.0, 1.0);
    vec3 baseColor = fsIn.baseColorRoughness.rgb;
    if (fsParams.uHasDiffuseTexture != 0)
    {
        baseColor *= texture(uDiffuseTexture, addressed).rgb;
    }
    vec3 n = normalize(fsIn.shadingNormal);
    if (fsParams.uHasNormalTexture != 0) {
        vec3 t = normalize(fsIn.tangent.xyz - n * dot(n, fsIn.tangent.xyz));
        vec3 b = cross(n, t) * fsIn.tangent.w;
        vec3 mapped = texture(uNormalTexture, addressed).xyz * 2.0 - 1.0;
        mapped.y = -mapped.y; // green-up points toward the top image row (-V)
        n = normalize(mat3(t, b, n) * mapped);
    }
    vec3 orm = fsParams.uHasORMTexture != 0 ? texture(uORMTexture, addressed).rgb : vec3(1.0);
    vec3 emissive = fsIn.emissiveTilingX.rgb;
    if (fsParams.uHasEmissiveTexture != 0) emissive *= texture(uEmissiveTexture, addressed).rgb;
#ifdef FORWARD_TRANSLUCENCY
    oSceneColor = vec4(emissive + shadeTranslucency(baseColor, n, orm), fsIn.metallicMicroOcclusionAOOpacity.w);
#else
    // Coverage is alpha > 0.5. Carry the height range above 1 on displaced receivers.
#ifdef TESSELLATED
    oPositionCoverage = vec4(fsIn.worldPosition, 1.0 + fsIn.tilingY.y);
#else
    oPositionCoverage = vec4(fsIn.worldPosition, 1.0);
#endif
    oGeometricNormal = vec4(normalize(fsIn.geometricNormal), fsIn.metallicMicroOcclusionAOOpacity.z * orm.r);
    oShadingNormal = vec4(n, fsIn.metallicMicroOcclusionAOOpacity.y);
    oBaseColorRoughness = vec4(baseColor, fsIn.baseColorRoughness.a * orm.g);
    oMaterialProperties = vec4(fsIn.metallicMicroOcclusionAOOpacity.x * orm.b, fsIn.tilingY.z, 0.0, 0.0);
    oIdentity = fsIn.identities;
    oPrecomputedLighting = vec4(0.0);
    oEmissive = vec4(emissive, 0.0);
#endif
}
