#pragma once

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

inline constexpr const char* PresentationFragment = R"GLSL(#version 330 core
in vec2 vUV;
layout(location = 0) out vec4 oColor;
uniform sampler2D uHDRInput;
uniform float uExposureEV;
uniform bool uDepthView;
uniform float uContrast, uSaturation, uVignetteIntensity, uVignetteRadius;
vec3 linearToSRGB(vec3 x)
{
    bvec3 cutoff = lessThanEqual(x, vec3(0.0031308));
    vec3 low = 12.92 * x;
    vec3 high = 1.055 * pow(max(x, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(high, low, cutoff);
}
vec3 acesFitted(vec3 x)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}
void main()
{
    vec3 linearColor = texture(uHDRInput, vUV).rgb;
    vec3 mapped = uDepthView
        ? linearColor
        : acesFitted(linearColor * exp2(uExposureEV));
    if (!uDepthView) {
        // The spec puts grading after ACES. Preserve the original path exactly at defaults.
        if (uSaturation != 1.0) {
            float luma = dot(mapped, vec3(0.2722287, 0.6740818, 0.0536895));
            mapped = max(vec3(0.0), mix(vec3(luma), mapped, uSaturation));
        }
        if (uContrast != 1.0)
            mapped = pow(max(mapped, vec3(0.0)) / 0.18, vec3(uContrast)) * 0.18;
        if (uVignetteIntensity > 0.0 && uVignetteRadius < 1.0) {
            float dist = length(vUV - vec2(0.5)) * 1.4142;
            float fade = clamp((dist - uVignetteRadius) / (1.0 - uVignetteRadius), 0.0, 1.0);
            mapped *= 1.0 - uVignetteIntensity * fade * fade;
        }
    }
    oColor = vec4(linearToSRGB(mapped), 1.0);
}
)GLSL";
} // namespace HybridPresentationShaders
