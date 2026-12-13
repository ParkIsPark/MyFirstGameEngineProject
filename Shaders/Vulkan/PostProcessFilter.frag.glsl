#version 450
// Eight point operations plus the split and kernel constants fit in 128 bytes.
// Longer runs use a std140 array, preserving the world format's 1024 entries.
layout(push_constant) uniform FilterParams {
#if KERNEL != 0 && KERNEL != 7
    vec4 uFilter;
#endif
    ivec2 uSplit;
#if KERNEL != 0
    float uInputScale;
#else
    float uBloomIntensity;
#endif
    int uAutoExposure;
#if !LONG_LIST
    vec3 uPoints[6];
#endif
};
#if LONG_LIST
layout(std140) uniform PointList { vec3 uPoints[768]; };
#endif
uniform sampler2D uEyeAdaptation;
float exposureScale(float manualScale)
{
    return uAutoExposure != 0 ? texelFetch(uEyeAdaptation, ivec2(0), 0).x : manualScale;
}
// (Type, Weight, Params) in serialized order. The split is the ACES boundary.
vec3 pointFilters(vec3 color, int first, int end)
{
    for (int i = first; i < end; ++i) {
        int group = 3 * (i / 4), lane = i % 4;
        vec3 tail = uPoints[group + 2];
        int type = (int(tail.z) >> (2 * lane)) & 3;
        vec2 args = lane == 3 ? tail.xy : vec2(uPoints[group][lane], uPoints[group+1][lane]);
        float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
        vec3 filtered;
        if (type == 0) filtered = 1.0 - color;
        else if (type == 1) filtered = vec3(luma);
        else if (type == 2) filtered = vec3(step(args.y, luma));
        else {
            float n = max(1.0, floor(args.y));
            filtered = floor(color * n) / n;
        }
        color = mix(color, filtered, args.x);
    }
    return color;
}
#if KERNEL == 0
#define FILTERED_TONEMAP
#include "Tonemap.glsl"
#else
layout(location = 0) out vec4 oColor;
uniform sampler2D uHDRInput;
#if KERNEL == 7
void main()
{
    vec3 color = texelFetch(uHDRInput, ivec2(gl_FragCoord.xy), 0).rgb * exposureScale(uInputScale);
    oColor = vec4(pointFilters(color, 0, uSplit.x), 1.0);
}
#else
#if KERNEL == 2
uniform sampler2D uOriginal;
#endif
// uFilter = weight, radius, vertical, encodeOutput.
vec3 tap(vec2 uv)
{
    vec3 c = texture(uHDRInput, uv).rgb;
#if KERNEL == 2
    if (uFilter.z > 0.0) return c; // H already applied the prefix.
#endif
    return pointFilters(c * exposureScale(uInputScale), 0, uSplit.x);
}
vec3 kernel(vec2 uv, vec2 d, vec3 center)
{
#if KERNEL == 1
    vec3 sum = vec3(0);
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            sum += tap(uv + vec2(x,y) * d);
    return sum / 9.0;
#elif KERNEL == 2
    // UE WeightedSampleSum, cross weight 0. Use discrete taps so that a
    // nonlinear prefix (e.g. Threshold) runs before any interpolation.
    vec2 axis = uFilter.z > 0.0 ? vec2(0,d.y) : vec2(d.x,0);
    int radius = int(ceil(uFilter.y));
    vec3 sum = center;
    float total = 1.0;
    for (int i = 1; i <= radius; ++i) {
        float dx = float(i) / uFilter.y;
        float w = exp(-16.7 * dx * dx);
        vec2 delta = axis * float(i);
        sum += w * (tap(uv - delta) + tap(uv + delta));
        total += 2.0 * w;
    }
    return sum / total;
#elif KERNEL == 3
    vec3 a[9];
    for (int i = 0; i < 9; ++i) {
        a[i] = tap(uv + vec2(i % 3 - 1, i / 3 - 1) * d);
        for (int j = i; j > 0; --j) {
            vec3 lo = min(a[j-1], a[j]);
            a[j] = max(a[j-1], a[j]);
            a[j-1] = lo;
        }
    }
    return a[4];
#elif KERNEL == 4
    vec3 sum = 9.0 * center;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            if (x != 0 || y != 0) sum -= tap(uv + vec2(x,y) * d);
    return sum;
#elif KERNEL == 5
    vec3 gx = vec3(0), gy = vec3(0);
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            vec3 c = tap(uv + vec2(x,y) * d);
            gx += c * float(x * (2 - abs(y)));
            gy += c * float(y * (2 - abs(x)));
        }
    return sqrt(gx*gx + gy*gy);
#elif KERNEL == 6
    return tap(uv + vec2(d.x,0)) - tap(uv - vec2(d.x,0)) + 0.5;
#endif
}
vec3 linearToSRGB(vec3 x)
{
    bvec3 cutoff = lessThanEqual(x, vec3(0.0031308));
    vec3 low = 12.92 * x;
    vec3 high = 1.055 * pow(max(x, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(high, low, cutoff);
}
void main()
{
    vec2 d = 1.0 / vec2(textureSize(uHDRInput, 0));
    vec2 uv = gl_FragCoord.xy * d;
    vec3 center = tap(uv);
    vec3 filtered = kernel(uv, d, center);
#if KERNEL == 2
    if (uFilter.z == 0.0) {
        oColor = vec4(filtered, 1.0);
        return;
    }
    center = pointFilters(texture(uOriginal, uv).rgb * exposureScale(uInputScale), 0, uSplit.x);
#endif
    vec3 color = mix(center, filtered, uFilter.x);
    color = pointFilters(color, uSplit.x, uSplit.y);
    oColor = vec4(uFilter.w > 0.0 ? linearToSRGB(color) : color, 1.0);
}
#endif
#endif
