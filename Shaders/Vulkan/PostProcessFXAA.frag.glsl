#version 450
layout(push_constant) uniform FXAAParams { int uEncodeOutput; };
layout(location=0) out vec4 oColor;
uniform sampler2D uHDRInput;
vec3 sampleColor(vec2 uv) { return textureLod(uHDRInput, uv, 0.0).rgb; }
float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

// FXAA 3.11 console path. Estimate the tangent from the four pixel
// corners, then reject the wide sample if it leaves the local luma range.
vec3 resolveEdge(vec2 uv, vec2 pixel)
{
    vec3 center = sampleColor(uv);
    vec2 halfPixel = pixel * 0.5;
    float nw = luma(sampleColor(uv - halfPixel));
    float ne = luma(sampleColor(uv + vec2(halfPixel.x, -halfPixel.y))) + 1.0/384.0;
    float se = luma(sampleColor(uv + halfPixel));
    float sw = luma(sampleColor(uv + vec2(-halfPixel.x, halfPixel.y)));
    float lo = min(min(nw, ne), min(sw, se));
    float hi = max(max(nw, ne), max(sw, se));
    float mid = luma(center);
    if (max(hi, mid) - min(lo, mid) < max(0.05, hi * 0.125)) return center;

    vec2 dir = vec2((sw-ne) + (se-nw), (sw-ne) - (se-nw));
    dir /= max(length(dir), 1e-6);
    vec2 nearStep = dir * halfPixel;
    float sharpness = 8.0 * min(abs(dir.x), abs(dir.y));
    vec2 farStep = 2.0 * pixel * clamp(dir / max(sharpness, 1e-6), -2.0, 2.0);
    vec3 inner = 0.5 * (sampleColor(uv - nearStep) + sampleColor(uv + nearStep));
    vec3 wide = 0.5 * inner + 0.25 * (sampleColor(uv - farStep) + sampleColor(uv + farStep));
    float result = luma(wide);
    return result < lo || result > hi ? inner : wide;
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
    vec2 pixel = 1.0 / vec2(textureSize(uHDRInput, 0));
    vec3 color = resolveEdge(gl_FragCoord.xy * pixel, pixel);
    oColor = vec4(uEncodeOutput != 0 ? linearToSRGB(color) : color, 1.0);
}
