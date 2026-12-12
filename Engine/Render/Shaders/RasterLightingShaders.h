#pragma once

namespace RasterLightingShaders
{
inline constexpr const char* FullscreenVertex = R"GLSL(#version 330 core
out vec2 vUV;
void main()
{
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    vUV = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

inline constexpr const char* LightingBeforePointLight = R"GLSL(#version 330 core
in vec2 vUV;
layout(location = 0) out vec4 oSceneColor;
#if GI_ON
uniform sampler2D uGIRadiance;
#endif
uniform sampler2D uPositionCoverage;
uniform sampler2D uGeometricNormal;
uniform sampler2D uShadingNormalModel;
uniform sampler2D uAlbedoShininess;
uniform sampler2D uSpecularMirror;
uniform usampler2D uIdentity;
uniform sampler2D uPrecomputedLighting;
uniform sampler2D uEmissive;
uniform sampler2D uDepth;
uniform sampler2D uSky;
uniform sampler2D uShadowMask;
uniform int uShadowMaskMode;
const int SHADOW_RASTER = 1;
const int SHADOW_RAY = 2;
uniform bool uHasSky;
uniform bool uDepthView;
uniform vec3 uEye;
uniform vec3 uCameraRight;
uniform vec3 uCameraUp;
uniform vec3 uCameraBackward;
uniform vec4 uFrustum;
uniform float uNearDistance;
uniform vec3 uEnvironmentTint;
uniform vec3 uSkyHorizon;
uniform vec3 uSkyZenith;
uniform float uSkyExponent;
uniform float uAmbientStrength;
const int MAX_POINT_LIGHTS = 16;
uniform int uPointLightCount;
uniform vec3 uPointLightPositions[MAX_POINT_LIGHTS];
uniform vec3 uPointLightSources[MAX_POINT_LIGHTS];
)GLSL";

inline constexpr const char* LightingAfterPointLight = R"GLSL(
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
    if (!uHasSky) return gradientSky(direction);
    vec3 d = normalize(direction);
    float u = atan(d.z, d.x) * 0.1591549431 + 0.5;
    float v = asin(clamp(d.y, -1.0, 1.0)) * 0.3183098862 + 0.5;
    return texture(uSky, vec2(u, v)).rgb;
}
vec3 ambientAt(vec3 normal, vec3 ambientCoefficient)
{
    vec3 N = normalize(normal);
    return ambientCoefficient * skyColor(N) * uEnvironmentTint *
           (0.5 * uAmbientStrength);
}
vec3 phongDirectAt(vec3 position, vec3 normal, vec3 albedo,
                   vec3 specularColor, float shininess, vec3 mask)
{
    vec3 N = normalize(normal);
    vec3 V = normalize(uEye - position);
    vec3 direct = vec3(0.0);
    for (int i = 0; i < uPointLightCount; ++i)
    {
        vec3 diffuse;
        vec3 specular;
        evaluatePointLight(position, N, V, albedo, specularColor, shininess,
                           uPointLightPositions[i], uPointLightSources[i],
                           diffuse, specular);
        float visibility = uShadowMaskMode == SHADOW_RASTER && i == uShadowLightIndex ? mask.r : 1.0;
        direct += (diffuse + specular) * visibility;
    }
    return uShadowMaskMode == SHADOW_RAY ? direct * mask : direct;
}
void main()
{
    vec2 uv = vUV;
    vec4 positionCoverage = texture(uPositionCoverage, uv);
#if LIGHT_STAGE_SHADOW_PROJECTION
    vec3 normal = texture(uShadingNormalModel, uv).xyz;
    float visibility = positionCoverage.a > 0.5 ? pointShadow(positionCoverage.xyz, normalize(normal)) : 1.0;
    oSceneColor = vec4(vec3(visibility), 1.0);
#elif LIGHT_STAGE_INDIRECT
    if (uDepthView)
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
#if GI_ON
    vec3 indirect = texture(uGIRadiance, uv).rgb;
#else
    vec4 normalModel = texture(uShadingNormalModel, uv);
    vec4 geometricNormal = texture(uGeometricNormal, uv);
    vec3 ambientCoefficient = vec3(geometricNormal.a,
                                  texture(uPrecomputedLighting, uv).a,
                                  emissiveData.a);
    int model = int(normalModel.w + 0.5);
    vec3 normal = model == 0 ? geometricNormal.xyz : normalModel.xyz;
    vec3 indirect = ambientAt(normal, ambientCoefficient);
#endif
    oSceneColor = vec4(emissiveData.rgb + indirect, 1.0);
#elif LIGHT_STAGE_DIRECT
    if (uDepthView || positionCoverage.a <= 0.5)
    {
        oSceneColor = vec4(0.0);
        return;
    }
    vec4 normalModel = texture(uShadingNormalModel, uv);
    int model = int(normalModel.w + 0.5);
    vec3 mask = uShadowMaskMode == 0 ? vec3(1.0) : texture(uShadowMask, uv).rgb;
    if (model == 0 || model == 1)
    {
        vec3 direct = texture(uPrecomputedLighting, uv).rgb;
        oSceneColor = vec4(uShadowMaskMode == SHADOW_RAY ? direct * mask : direct, 0.0);
        return;
    }
    vec4 albedoShininess = texture(uAlbedoShininess, uv);
    vec4 specularMirror = texture(uSpecularMirror, uv);
    oSceneColor = vec4(phongDirectAt(
        positionCoverage.xyz, normalModel.xyz, albedoShininess.rgb,
        specularMirror.rgb, albedoShininess.a, mask), 0.0);
#endif
}
)GLSL";

inline constexpr const char* ReflectionFragment = R"GLSL(#version 330 core
in vec2 vUV;
uniform sampler2D uPositionCoverage;
uniform sampler2D uEmissive;
uniform sampler2D uOpticalContribution;
layout(location = 0) out vec4 oSceneColor;

void main()
{
    vec2 uv = vUV;
    if (texture(uPositionCoverage, uv).a <= 0.5)
    {
        oSceneColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec4 optical = texture(uOpticalContribution, uv);
    vec3 emissive = texture(uEmissive, uv).rgb;
    // The destination already contains emissive. Restore the share removed by
    // the optical destination factor so only indirect and direct light fade.
    oSceneColor = vec4(optical.rgb + (1.0 - optical.a) * emissive, optical.a);
}
)GLSL";

}
