#version 450
#extension GL_GOOGLE_include_directive : require
#include "IBLSampling.glsl"

layout(local_size_x=8, local_size_y=8) in;
layout(rgba16f) uniform writeonly image2DArray oCube;
uniform sampler2D uSky;
layout(push_constant) uniform BakeParameters {
    vec3 uHorizon;
    vec3 uZenith;
    float uExponent;
    float uRoughness;
    int uHasHDRI;
    int uDiffuse;
};

vec3 cubeDirection(vec2 uv, int face)
{
    if (face == 0) return normalize(vec3(1, -uv.y, -uv.x));
    if (face == 1) return normalize(vec3(-1, -uv.y, uv.x));
    if (face == 2) return normalize(vec3(uv.x, 1, uv.y));
    if (face == 3) return normalize(vec3(uv.x, -1, -uv.y));
    if (face == 4) return normalize(vec3(uv.x, -uv.y, 1));
    return normalize(vec3(-uv.x, -uv.y, -1));
}

vec3 skyRadiance(vec3 d)
{
    if (uHasHDRI != 0) {
        float longitude = (d.x == 0.0 && d.z == 0.0) ? 0.0 : atan(d.z, d.x);
        vec2 uv = vec2(longitude * 0.1591549431 + 0.5,
                       asin(clamp(d.y, -1.0, 1.0)) * 0.3183098862 + 0.5);
        return textureLod(uSky, uv, 0.0).rgb;
    }
    float k = pow(clamp(d.y * 0.5 + 0.5, 0.0, 1.0), max(uExponent, 0.01));
    return mix(uHorizon, uZenith, k);
}

void main()
{
    ivec3 pixel = ivec3(gl_GlobalInvocationID);
    ivec3 size = imageSize(oCube);
    if (any(greaterThanEqual(pixel, size))) return;
    vec3 N = cubeDirection(2.0 * (vec2(pixel.xy) + 0.5) / vec2(size.xy) - 1.0, pixel.z);
    if (uDiffuse == 0 && uRoughness == 0.0) {
        imageStore(oCube, pixel, vec4(skyRadiance(N), 1.0));
        return;
    }

    vec3 up = abs(N.z) < 0.999 ? vec3(0, 0, 1) : vec3(1, 0, 0);
    vec3 tangent = normalize(cross(up, N));
    mat3 basis = mat3(tangent, cross(N, tangent), N);
    vec3 sum = vec3(0.0);
    float totalWeight = 0.0;
    const uint sampleCount = 256;
    for (uint i = 0; i < sampleCount; ++i) {
        vec2 xi = hammersley(i, sampleCount);
        if (uDiffuse != 0) {
            // Cosine-weighted sampling estimates irradiance / pi. A uniform
            // environment retains its radiance in the engine's Lambert units.
            vec3 L = hemisphereDirection(sqrt(1.0 - xi.y), 2.0 * BRDF_PI * xi.x);
            sum += skyRadiance(basis * L);
            totalWeight += 1.0;
        } else {
            // Split-sum prefilter assumes N = V = R.
            vec3 H = sampleGGX(xi, uRoughness);
            vec3 L = reflect(vec3(0, 0, -1), H);
            if (L.z > 0.0) {
                sum += skyRadiance(basis * L) * L.z;
                totalWeight += L.z;
            }
        }
    }
    imageStore(oCube, pixel, vec4(sum / max(totalWeight, 1.0e-6), 1.0));
}
