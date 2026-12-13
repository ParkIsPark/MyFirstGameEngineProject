uniform sampler2D uPrevDepth, uPrevNormal;
uniform usampler2D uPrevIdentity;

// Use one nearest texel for all tests and the subsequent fetch. Bilinear
// history would mix an untested neighbour across a disocclusion boundary.
bool previousPixel(vec3 world, vec3 normal, uvec2 ids, out ivec2 pixel)
{
    vec4 clip = uPrevViewProj * vec4(world, 1.0);
    if (clip.w <= 0.0 || ids.x == 0u) return false;
    vec3 ndc = clip.xyz / clip.w;
    vec2 uv = ndc.xy * vec2(0.5, -0.5) + 0.5;
    float z = ndc.z;
    if (any(lessThan(uv, vec2(0))) || any(greaterThanEqual(uv, vec2(1))) ||
        z < 0.0 || z > 1.0) return false;
    pixel = ivec2(uv * vec2(textureSize(uPrevDepth, 0)));
    if (any(notEqual(texelFetch(uPrevIdentity, pixel, 0).rg, ids))) return false;
    // Perspective depth is affine in 1/distance. Allow ~1% relative
    // difference plus a few D24 quantization steps at the far plane.
    float depth = texelFetch(uPrevDepth, pixel, 0).r;
    if (abs(depth - z) > max(0.0000005, 0.01 * (1.0 - z))) return false;
    return dot(normalize(texelFetch(uPrevNormal, pixel, 0).xyz), normal) >= 0.95;
}
