#version 450
layout(push_constant) uniform BloomParams {
    vec4 uBloomParams;
    int uStage;
};
uniform sampler2D uHDRInput, uSecondary;
layout(location=0) out vec4 oColor;
void main()
{
    vec2 uv = gl_FragCoord.xy * uBloomParams.xy;
    vec3 c = texture(uHDRInput, uv).rgb;
    if (uStage == 0) {
        // Threshold in the same exposed linear space as Tonemap.
        // A negative scale selects the current frame's GPU exposure.
        c *= uBloomParams.z < 0.0 ? texelFetch(uSecondary, ivec2(0), 0).x : uBloomParams.z;
        float luminance = dot(c, vec3(0.2126390059, 0.7151686788, 0.0721923154));
        if (uBloomParams.w > -1.0)
            c *= clamp((luminance - uBloomParams.w) * 0.5, 0.0, 1.0);
    } else if (uStage == 2) {
        c = c * uBloomParams.z + texture(uSecondary, uv).rgb * uBloomParams.w;
    }
    // Stage 1 uses UE's bilinear downsample at the output pixel center.
    oColor = vec4(c, 1.0);
}
