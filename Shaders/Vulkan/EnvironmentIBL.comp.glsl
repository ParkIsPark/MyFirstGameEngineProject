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

vec3 skyRadiance(vec3 d, float sampleSolidAngle, float equatorTexelSolidAngle)
{
    if (uHasHDRI != 0) {
        float longitude = (d.x == 0.0 && d.z == 0.0) ? 0.0 : atan(d.z, d.x);
        vec2 uv = vec2(longitude * 0.1591549431 + 0.5,
                       asin(clamp(d.y, -1.0, 1.0)) * 0.3183098862 + 0.5);
        // Equirectangular texels shrink with latitude. The center of the pole
        // row gives the smallest solid angle represented by the source.
        float pole = sin(0.5 * BRDF_PI / float(textureSize(uSky, 0).y));
        float cosLatitude = sqrt(max(1.0 - d.y * d.y, pole * pole));
        float lod = sampleSolidAngle > 0.0 ?
            max(0.0, 0.5 * log2(sampleSolidAngle / (equatorTexelSolidAngle * cosLatitude))) : 0.0;
        return textureLod(uSky, uv, lod).rgb;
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
        imageStore(oCube, pixel, vec4(skyRadiance(N, 0.0, 1.0), 1.0));
        return;
    }

    vec3 up = abs(N.z) < 0.999 ? vec3(0, 0, 1) : vec3(1, 0, 0);
    vec3 tangent = normalize(cross(up, N));
    mat3 basis = mat3(tangent, cross(N, tangent), N);
    vec3 sum = vec3(0.0);
    float totalWeight = 0.0;
    uint sampleCount = (uDiffuse != 0 || uRoughness >= 0.5) ? 1024u : 512u;
    vec2 sourceSize = vec2(textureSize(uSky, 0));
    float equatorTexelSolidAngle = (2.0 * BRDF_PI * BRDF_PI) / (sourceSize.x * sourceSize.y);
    for (uint i = 0; i < sampleCount; ++i) {
        vec2 xi = hammersley(i, sampleCount);
        if (uDiffuse != 0) {
            // Cosine-weighted sampling estimates irradiance / pi. A uniform
            // environment retains its radiance in the engine's Lambert units.
            vec3 L = hemisphereDirection(sqrt(1.0 - xi.y), 2.0 * BRDF_PI * xi.x);
            float pdf = L.z / BRDF_PI;
            // A one-mip margin makes the wide irradiance convolution stable
            // when a bright disc is smaller than the spacing between samples.
            sum += skyRadiance(basis * L, 4.0 / (float(sampleCount) * pdf), equatorTexelSolidAngle);
            totalWeight += 1.0;
        } else {
            // Split-sum prefilter assumes N = V = R.
            vec3 H = sampleGGX(xi, uRoughness);
            vec3 L = reflect(vec3(0, 0, -1), H);
            if (L.z > 0.0) {
                // At N = V the half-vector PDF D*NoH divided by the
                // reflection Jacobian 4*VoH reduces to D/4.
                float pdf = 0.25 * D_GGX(H.z, uRoughness);
                sum += skyRadiance(basis * L, 1.0 / (float(sampleCount) * pdf), equatorTexelSolidAngle) * L.z;
                totalWeight += L.z;
            }
        }
    }
    imageStore(oCube, pixel, vec4(sum / max(totalWeight, 1.0e-6), 1.0));
}
