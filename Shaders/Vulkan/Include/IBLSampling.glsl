#ifndef IBL_SAMPLING_GLSL
#define IBL_SAMPLING_GLSL

#include "BRDF.glsl"

vec2 hammersley(uint i, uint count)
{
    return vec2(float(i) / float(count), float(bitfieldReverse(i)) * 2.3283064365386963e-10);
}

vec3 hemisphereDirection(float cosine, float azimuth)
{
    float sine = sqrt(max(1.0 - cosine * cosine, 0.0));
    return vec3(cos(azimuth) * sine, sin(azimuth) * sine, cosine);
}

vec3 sampleGGX(vec2 xi, float roughness)
{
    float r = clamp(roughness, BRDF_MIN_ROUGHNESS, 1.0);
    float cosine = sqrt((1.0 - xi.y) / (1.0 + (r * r - 1.0) * xi.y));
    return hemisphereDirection(cosine, 2.0 * BRDF_PI * xi.x);
}

#endif
