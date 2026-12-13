#pragma once
#include <string>

namespace HybridPresentationShaders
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

inline constexpr const char* DisplayConversion = R"GLSL(
vec3 linearToSRGB(vec3 x)
{
    bvec3 cutoff = lessThanEqual(x, vec3(0.0031308));
    vec3 low = 12.92 * x;
    vec3 high = 1.055 * pow(max(x, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(high, low, cutoff);
}
)GLSL";

inline const std::string PresentationFragment = std::string(R"GLSL(#version 330 core
in vec2 vUV;
layout(location = 0) out vec4 oColor;
uniform sampler2D uHDRInput;
#ifdef FILTERED_TONEMAP
uniform sampler2D uBloom;
#endif
uniform float uExposureEV;
uniform bool uDepthView;
uniform bool uCopyOnly, uEncodeOutput;
uniform float uContrast, uSaturation, uVignetteIntensity;
)GLSL") + DisplayConversion + R"GLSL(
vec3 acesFitted(vec3 x)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}
// UE ACESCommon.ush matrices, including D65/D60 chromatic adaptation.
vec3 srgbLinearToAP1(vec3 c) { return vec3(
                dot(c, vec3(0.6130974024, 0.3395231461, 0.0473794514)),
                dot(c, vec3(0.0701937225, 0.9163538791, 0.0134523986)),
                dot(c, vec3(0.0206155929, 0.1095697729, 0.8698146341))); }
vec3 ap1ToSrgbLinear(vec3 c) { return vec3(
                dot(c, vec3(1.7050509926, -0.6217921205, -0.0832588722)),
                dot(c, vec3(-0.1302564175, 1.1408047365, -0.0105483190)),
                dot(c, vec3(-0.0240033568, -0.1289689761, 1.1529723328))); }
void main()
{
    vec3 linearColor = texture(uHDRInput, vUV).rgb;
    vec3 mapped = linearColor;
    if (!(uDepthView || uCopyOnly)) {
        vec3 exposed = linearColor * exp2(uExposureEV);
#ifdef FILTERED_TONEMAP
        exposed = pointFilters(exposed, 0, uSplit.x);
        if (uBloomIntensity > 0.0)
            exposed += texture(uBloom, vUV).rgb * uBloomIntensity;
#endif
        if (uVignetteIntensity > 0.0) {
            vec2 size = vec2(textureSize(uHDRInput, 0));
            float aspect = size.y / size.x;
            vec2 pos = (vUV * 2.0 - 1.0) * vec2(1.0, aspect) * sqrt(2.0 / (1.0 + aspect * aspect));
            pos *= uVignetteIntensity;
            float cosine2 = 1.0 / (dot(pos, pos) + 1.0);
            exposed *= cosine2 * cosine2;
        }
        if (uSaturation != 1.0 || uContrast != 1.0) {
            vec3 ap1 = srgbLinearToAP1(exposed);
            float luma = dot(ap1, vec3(0.2722287168, 0.6740817658, 0.0536895174));
            ap1 = max(vec3(0.0), mix(vec3(luma), ap1, uSaturation));
            ap1 = pow(ap1 / 0.18, vec3(uContrast)) * 0.18;
            exposed = max(vec3(0.0), ap1ToSrgbLinear(ap1));
        }
        mapped = acesFitted(exposed);
#ifdef FILTERED_TONEMAP
        mapped = pointFilters(mapped, uSplit.x, uSplit.y);
#endif
    }
    oColor = vec4((uEncodeOutput) ? linearToSRGB(mapped) : mapped, 1.0);
}
)GLSL";
inline constexpr const char* BloomFragment = R"GLSL(#version 330 core
uniform vec4 uBloomParams;
uniform int uStage;
uniform sampler2D uHDRInput, uSecondary;
layout(location=0) out vec4 oColor;
void main()
{
    vec2 uv = gl_FragCoord.xy * uBloomParams.xy;
    vec3 c = texture(uHDRInput, uv).rgb;
    if (uStage == 0) {
        // Threshold in the same exposed linear space as Tonemap.
        c *= uBloomParams.z;
        float luminance = dot(c, vec3(0.2126390059, 0.7151686788, 0.0721923154));
        if (uBloomParams.w > -1.0)
            c *= clamp((luminance - uBloomParams.w) * 0.5, 0.0, 1.0);
    } else if (uStage == 2) {
        c = c * uBloomParams.z + texture(uSecondary, uv).rgb * uBloomParams.w;
    }
    // Stage 1 uses UE's bilinear downsample at the output pixel center.
    oColor = vec4(c, 1.0);
}
)GLSL";
inline const std::string FXAAFragment = std::string(R"GLSL(#version 330 core
uniform int uEncodeOutput;
layout(location=0) out vec4 oColor;
uniform sampler2D uHDRInput;
)GLSL") + DisplayConversion + R"GLSL(
vec3 sampleColor(vec2 uv) { return textureLod(uHDRInput, uv, 0.0).rgb; }
// Contrast thresholds are perceptual. Keep interpolation in linear LDR.
float luma(vec3 c) { return dot(linearToSRGB(c), vec3(0.299, 0.587, 0.114)); }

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
void main()
{
    vec2 pixel = 1.0 / vec2(textureSize(uHDRInput, 0));
    vec3 color = resolveEdge(gl_FragCoord.xy * pixel, pixel);
    oColor = vec4(uEncodeOutput != 0 ? linearToSRGB(color) : color, 1.0);
}
)GLSL";
} // namespace HybridPresentationShaders
