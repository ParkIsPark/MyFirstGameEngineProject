#include "ShadingModels.glsl"
#if SHADING_PBR
#include "EnvironmentLighting.glsl"
#endif

layout(location = 0) out vec4 oSceneColor;
layout(std140) uniform LightingParams {
    vec3 uEye, uCameraBackward;
    int uOrthographic;
    int uHasSky;
    vec3 uEnvironmentTint, uSkyHorizon, uSkyZenith;
    float uSkyExponent, uAmbientStrength;
    int uPointLightCount, uDirectionalLightBase, uDirectionalLightCount;
    vec3 uPointLightPositions[16], uPointLightSources[16], uPointLightRadii[16];
    vec3 uShadowLightPosition;
    float uShadowNear, uShadowFar, uShadowTexel;
    int uShadowLightIndex;
    mat4 uSunMatrix;
    float uSunTexel, uSunDepthScale;
    int uSunShadowIndex;
#if SHADING_PBR
    int uHasIBL;
#endif
};
uniform sampler2D uSky;
#include "RasterEnvironment.glsl"

vec4 shadeTranslucency(vec3 baseColor, vec3 N, vec3 orm)
{
    vec3 position = fsIn.worldPosition;
    vec3 V = uOrthographic != 0 ? uCameraBackward : normalize(uEye - position);
    vec3 geometric = normalize(fsIn.geometricNormal);
    float heightRange = fsIn.tilingY.y;
    float opacity = clamp(fsIn.metallicMicroOcclusionAOOpacity.w, 0.0, 1.0);
    vec3 properties = fsIn.metallicMicroOcclusionAOOpacity.xyz;
    LightingMaterial material = makeLightingMaterial(baseColor, properties.x * orm.b,
        fsIn.baseColorRoughness.a * orm.g, properties.z * orm.r, properties.y, fsIn.tilingY.z);
#if SHADING_PBR
    vec3 diffuse = uHasIBL != 0 ? iblDiffuse(material, N) : skyColor(N) * material.ka;
    vec3 specular = uHasIBL != 0 ? iblSpecular(material, N, V) :
        skyColor(reflect(-V, N)) * unfilteredSkySpecularWeight(material, dot(N, V));
    vec3 f0 = material.f0;
    vec3 result = (diffuse * opacity + specular) * uEnvironmentTint * uAmbientStrength;
#else
    vec3 f0 = material.ks;
    vec3 result = ambientAt(N, material.ka) * opacity;
#endif
    for (int i = 0; i < uPointLightCount; ++i) {
        vec3 df, ss;
        evaluatePointLight(position, N, V, material, uPointLightPositions[i], uPointLightSources[i], uPointLightRadii[i].x, true, df, ss);
        float visibility = i == uShadowLightIndex ? pointShadow(position, heightRange > 0.0 ? geometric : N) : 1.0;
        result += (df * opacity + ss) * visibility;
    }
    for (int i = uDirectionalLightBase; i < uDirectionalLightBase + uDirectionalLightCount; ++i) {
        vec3 df, ss;
        evaluateDirectionalLight(N, V, material, uPointLightPositions[i], uPointLightSources[i], true, df, ss);
        float visibility = i == uSunShadowIndex ?
            directionalShadow(position, geometric, uPointLightPositions[i], heightRange) : 1.0;
        result += (df * opacity + ss) * visibility;
    }
    // One destination factor for RGB. Use luminance for tinted metallic Fresnel.
    vec3 fresnel = F_Schlick(f0, clamp(abs(dot(N, V)), 0.0, 1.0));
    float F = clamp(dot(fresnel, vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
    return vec4(result, mix(opacity, 1.0, F));
}
