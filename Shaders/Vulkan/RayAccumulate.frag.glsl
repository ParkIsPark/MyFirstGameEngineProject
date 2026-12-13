#version 450
#extension GL_GOOGLE_include_directive : require
layout(std140) uniform FSParams {
    float uCurrentWeight;
    int uReset, uReproject;
    mat4 uPrevViewProj;
};
#include "RayHistory.glsl"
layout(location=0) in vec2 vUV;
layout(location=0) out vec4 oColor;
uniform sampler2D uCurrent, uHistory, uPositionCoverage, uShadingNormal;
uniform usampler2D uIdentity;
void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 current = texelFetch(uCurrent, pixel, 0);
    if (!finiteRaySample(current)) { oColor = vec4(0.0); return; }
    oColor = current;
    if (uReset != 0 || uCurrentWeight >= 1.0) return;
    ivec2 previous = pixel;
    if (uReproject != 0) {
        vec4 position = texelFetch(uPositionCoverage, pixel, 0);
        if (position.a <= 0.5 || !previousPixel(position.xyz,
                normalize(texelFetch(uShadingNormal, pixel, 0).xyz),
                texelFetch(uIdentity, pixel, 0).rg, previous)) return;
    }
    vec4 history = texelFetch(uHistory, previous, 0);
    if (!finiteRaySample(history) || current.a < 0.0 || history.a < 0.0) return;
    // Zero coverage marks a discarded GI sample. Start fresh on recovery.
    if (history.a == 0.0 && current.a > 0.0) return;
    oColor = mix(history, current, uCurrentWeight);
}
