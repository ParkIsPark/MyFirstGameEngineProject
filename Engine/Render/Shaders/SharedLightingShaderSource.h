#pragma once

#include "HardwareRasterShaders.h"
#include "RayEffectsComputeShaders.h"
#include "RayEffectsReconstructionShaders.h"
#include "RayEffectsFragmentShaders.h"
#include "RasterLightingShaders.h"

#include <string>

namespace SharedLightingShaderSource
{
inline std::string PointShadowFunctions()
{
    return R"GLSL(
uniform samplerCube uShadowCube;
uniform vec3 uShadowLightPosition;
uniform float uShadowNear, uShadowFar, uShadowTexel;
uniform int uShadowLightIndex;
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
)GLSL";
}
inline std::string PointLightFunctions()
{
    return R"GLSL(
void evaluatePointLight(vec3 position, vec3 normal, vec3 viewDirection,
                        vec3 albedo, vec3 specularColor, float shininess,
                        vec3 lightPosition, vec3 lightSource, float radius,
                        out vec3 diffuse, out vec3 specular)
{
    vec3 toLight = lightPosition - position;
    float rawDistanceSquared = dot(toLight, toLight);
    float distanceSquared = max(rawDistanceSquared, 0.01);
    vec3 L = rawDistanceSquared > 1.0e-12
        ? toLight * inversesqrt(rawDistanceSquared) : vec3(0.0, 1.0, 0.0);
    vec3 H = normalize(L + viewDirection);
    vec3 incident = lightSource / distanceSquared;
    if (radius > 0.0) {
        float ratio2 = rawDistanceSquared / (radius * radius);
        float window = clamp(1.0 - ratio2 * ratio2, 0.0, 1.0);
        incident *= window * window;
    }
    float NdotL = max(dot(normal, L), 0.0);
    diffuse = albedo * incident * NdotL;
    specular = NdotL > 0.0 ? specularColor * incident *
        pow(max(dot(normal, H), 0.0), max(shininess, 1.0)) : vec3(0.0);
}
)GLSL";
}

inline std::string BuildHardwareGeometryShader()
{
    return std::string(HardwareRasterShaders::GeometryBeforePointLight) +
        PointLightFunctions() + HardwareRasterShaders::GeometryAfterPointLight;
}

inline std::string BuildRasterLightingFragmentShader()
{
    return std::string(RasterLightingShaders::LightingBeforePointLight) +
        PointLightFunctions() + PointShadowFunctions() + RasterLightingShaders::LightingAfterPointLight;
}

inline std::string BuildRayEffectsFragmentShader()
{
    return std::string(RayEffectsFragmentShaders::EffectsBeforePointLight) +
        PointLightFunctions() + RayEffectsFragmentShaders::EffectsAfterPointLight;
}

inline std::string BuildRayEffectsComputeShader()
{
    return std::string(RayEffectsComputeShaders::EffectsBeforePointLight) +
        RayEffectsReconstructionShaders::History + PointLightFunctions() + RayEffectsComputeShaders::EffectsAfterPointLight;
}
}
