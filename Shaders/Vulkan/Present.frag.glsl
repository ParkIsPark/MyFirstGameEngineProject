#version 450
layout(std140) uniform FSParams {
    float uExposureEV;
    int uDepthView;
    float uContrast;
    float uSaturation;
    float uVignetteIntensity;
    float uVignetteRadius;
};
layout(location=0) in vec2 vUV;
layout(location = 0) out vec4 oColor;
uniform sampler2D uHDRInput;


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
    vec3 linearColor = texture(uHDRInput, vec2(vUV.x, 1.0-vUV.y)).rgb;
    vec3 mapped = (uDepthView != 0) ? linearColor
        : acesFitted(linearColor * exp2(uExposureEV));
    if (uDepthView == 0) {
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
