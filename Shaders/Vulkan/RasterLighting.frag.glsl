#version 450
#extension GL_GOOGLE_include_directive : require
#include "ShadingModels.glsl"
#if SHADING_PBR && LIGHT_STAGE_INDIRECT
#include "EnvironmentLighting.glsl"
#endif
layout(std140) uniform FSParams {
    int uHasSky;
    int uDepthView;
    vec3 uEye;
    vec3 uCameraRight;
    vec3 uCameraUp;
    vec3 uCameraBackward;
    vec4 uFrustum;
    float uNearDistance;
    vec3 uEnvironmentTint;
    vec3 uSkyHorizon;
    vec3 uSkyZenith;
    float uSkyExponent;
    float uAmbientStrength;
    int uPointLightCount, uDirectionalLightBase, uDirectionalLightCount;
    vec3 uPointLightPositions[16];
    vec3 uPointLightSources[16];
    vec3 uShadowLightPosition;
    float uShadowNear, uShadowFar, uShadowTexel;
    int uShadowLightIndex;
    int uShadowMaskMode, uProjectSun;
    mat4 uSunMatrix;
    float uSunTexel, uSunDepthScale;
    int uSunShadowIndex;
#if SHADING_PBR
    float uRayReflectionStrength;
#if LIGHT_STAGE_INDIRECT
    int uHasIBL;
#endif
#endif
};
layout(location=0) in vec2 vUV;
layout(location = 0) out vec4 oSceneColor;
#if GI_ON
uniform sampler2D uGIRadiance;
#endif
uniform sampler2D uPositionCoverage;
uniform sampler2D uGeometricNormal;
uniform sampler2D uShadingNormal;
uniform sampler2D uBaseColorRoughness;
uniform sampler2D uMaterialProperties;
uniform sampler2D uEmissive;
uniform sampler2D uDepth;
uniform sampler2D uSky;
uniform sampler2D uShadowMask;
const int SHADOW_RASTER = 1;
const int SHADOW_RAY = 2;

LightingMaterial readMaterial(vec2 uv)
{
    vec4 baseColorRoughness = texture(uBaseColorRoughness, uv);
    float metallic = texture(uMaterialProperties, uv).r;
    float ao = texture(uGeometricNormal, uv).a;
    float microOcclusion = texture(uShadingNormal, uv).a;
    return makeLightingMaterial(baseColorRoughness.rgb, metallic, baseColorRoughness.a, ao, microOcclusion);
}

uniform samplerCube uShadowCube;
#include "DirectionalShadow.glsl"

float pointShadow(vec3 position, vec3 normal) {
    vec3 d=position-uShadowLightPosition;
    float distanceToLight=length(d);
    if (distanceToLight<=uShadowNear) return 1.0;
    vec3 N=normalize(normal);
    float NdotL=clamp(dot(N,-d/distanceToLight),0.0,1.0);
    float normalOffset=distanceToLight*uShadowTexel*sqrt(max(1.0-NdotL*NdotL,0.0));
    d+=N*normalOffset;
    float major=max(max(abs(d.x),abs(d.y)),abs(d.z));
    if (major<=uShadowNear || major>=uShadowFar) return 1.0;
    float expected=uShadowFar/(uShadowFar-uShadowNear)-uShadowFar*uShadowNear/((uShadowFar-uShadowNear)*major);
    float slope=1.0-NdotL;
    float bias=0.00015+min(0.0015*slope,0.00075);
    vec3 direction=normalize(d);
    vec3 tangent=normalize(cross(direction,abs(direction.y)<0.99 ? vec3(0,1,0) : vec3(1,0,0)));
    vec3 bitangent=cross(direction,tangent);
    vec3 offsets[5]=vec3[5](vec3(0),tangent,-tangent,bitangent,-bitangent);
    float visible=0.0;
    for(int k=0;k<5;++k) visible += expected-bias<=texture(uShadowCube,direction+offsets[k]*uShadowTexel).r ? 1.0 : 0.0;
    return visible/5.0;
}

vec3 viewRay(vec2 uv)
{
    float x = mix(uFrustum.x, uFrustum.y, uv.x);
    float y = mix(uFrustum.z, uFrustum.w, uv.y);
    return normalize(-uNearDistance * uCameraBackward + x * uCameraRight + y * uCameraUp);
}
vec3 gradientSky(vec3 direction)
{
    float k = pow(clamp(direction.y * 0.5 + 0.5, 0.0, 1.0),
                  max(uSkyExponent, 0.01));
    return mix(uSkyHorizon, uSkyZenith, k);
}
vec3 skyColor(vec3 direction)
{
    if ((uHasSky == 0)) return gradientSky(direction);
    vec3 d = normalize(direction);
    // Longitude is undefined at the poles. Keep the same zero-longitude
    // convention used by the reference renderer instead of invoking atan(0,0).
    float longitude = (d.x == 0.0 && d.z == 0.0) ? 0.0 : atan(d.z, d.x);
    float u = longitude * 0.1591549431 + 0.5;
    float v = asin(clamp(d.y, -1.0, 1.0)) * 0.3183098862 + 0.5;
    return texture(uSky, vec2(u, v)).rgb;
}
vec3 ambientAt(vec3 normal, vec3 ambientCoefficient)
{
    vec3 N = normalize(normal);
    return ambientCoefficient * skyColor(N) * uEnvironmentTint *
           (0.5 * uAmbientStrength);
}
vec3 directAt(vec3 position, vec3 normal, LightingMaterial material, vec3 mask, vec2 uv)
{
    vec3 N = normalize(normal);
    vec3 V = normalize(uEye - position);
    vec3 direct = vec3(0.0);
    for (int i = 0; i < uPointLightCount; ++i)
    {
        vec3 diffuse;
        vec3 specular;
        evaluatePointLight(position, N, V, material,
                                uPointLightPositions[i], uPointLightSources[i], true,
                           diffuse, specular);
        float visibility = uShadowMaskMode == SHADOW_RASTER && i == uShadowLightIndex ? mask.r : 1.0;
        direct += (diffuse + specular) * visibility;
    }
    for (int i = uDirectionalLightBase; i < uDirectionalLightBase + uDirectionalLightCount; ++i) {
        vec3 diffuse, specular;
        evaluateDirectionalLight(N, V, material, uPointLightPositions[i], uPointLightSources[i],
                                 true, diffuse, specular);
        float visibility = i == uSunShadowIndex ? textureLod(uSunShadow, uv, 0.0).r : 1.0;
        direct += (diffuse + specular) * visibility;
    }
    return uShadowMaskMode == SHADOW_RAY ? direct * mask : direct;
}
void main()
{
    vec2 uv = vec2(vUV.x, 1.0-vUV.y);
    vec4 positionCoverage = texture(uPositionCoverage, uv);
#if LIGHT_STAGE_SHADOW_PROJECTION
    vec3 normal = texture(uShadingNormal, uv).xyz;
    float visibility = 1.0;
    if (positionCoverage.a > 0.5) {
        if (uProjectSun != 0)
            visibility = directionalShadow(positionCoverage.xyz, texture(uGeometricNormal, uv).xyz,
                                           uPointLightPositions[uSunShadowIndex], positionCoverage.a - 1.0);
        else
            visibility = pointShadow(positionCoverage.xyz, positionCoverage.a > 1.0
                ? texture(uGeometricNormal, uv).xyz : normalize(normal));
    }
    oSceneColor = vec4(vec3(visibility), 1.0);
#elif LIGHT_STAGE_INDIRECT
    if (uDepthView != 0)
    {
        float depth = texture(uDepth, uv).r;
        float value = positionCoverage.a > 0.5 ? clamp(1.0 - depth, 0.0, 1.0) : 0.0;
        oSceneColor = vec4(vec3(value), 1.0);
        return;
    }
    if (positionCoverage.a <= 0.5)
    {
        oSceneColor = vec4(skyColor(viewRay(vUV)), 1.0);
        return;
    }
    vec4 emissiveData = texture(uEmissive, uv);
    LightingMaterial material = readMaterial(uv);
    vec3 normal = texture(uShadingNormal, uv).xyz;
#if GI_ON
    vec3 indirect = texture(uGIRadiance, uv).rgb;
#elif SHADING_PBR
    vec3 N = normalize(normal);
    vec3 diffuse = uHasIBL != 0 ? iblDiffuse(material, N) : skyColor(N) * material.ka;
    vec3 indirect = diffuse * uEnvironmentTint * uAmbientStrength;
#else
    vec3 indirect = ambientAt(normal, material.ka);
#endif
#if SHADING_PBR
    // RayEffects adds the complementary mirror share for this material's roughness.
    float reflectionBlend = pbrReflectionBlend(material, uRayReflectionStrength);
    if (reflectionBlend < 1.0) {
        vec3 N = normalize(normal);
        vec3 V = normalize(uEye - positionCoverage.xyz);
        vec3 specular = uHasIBL != 0 ? iblSpecular(material, N, V) :
            skyColor(reflect(-V, N)) * unfilteredSkySpecularWeight(material, dot(N, V));
        indirect += specular * uEnvironmentTint * uAmbientStrength * (1.0 - reflectionBlend);
    }
#endif
    oSceneColor = vec4(emissiveData.rgb + indirect, 1.0);
#elif LIGHT_STAGE_DIRECT
    if (uDepthView != 0 || positionCoverage.a <= 0.5)
    {
        oSceneColor = vec4(0.0);
        return;
    }
    vec3 mask = uShadowMaskMode == 0 ? vec3(1.0) : texture(uShadowMask, uv).rgb;
    oSceneColor = vec4(directAt(positionCoverage.xyz, texture(uShadingNormal, uv).xyz,
                                   readMaterial(uv), mask, uv), 0.0);
#endif
}
