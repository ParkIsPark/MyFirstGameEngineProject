#version 450
layout(std140) uniform FSParams {
    int uHasOpticalContribution;
};
layout(location=0) in vec2 vUV;
layout(location = 0) out vec4 oHDR;
uniform sampler2D uPositionCoverage;
uniform sampler2D uEnvironmentAmbient;
uniform sampler2D uSelectedDirect;
#if GI_ON
uniform sampler2D uGIRadiance;
#endif
uniform sampler2D uOpticalContribution;
uniform sampler2D uEmissive;

void main()
{
    vec3 environmentAmbient = texture(uEnvironmentAmbient, vec2(vUV.x, 1.0-vUV.y)).rgb;
    if (texture(uPositionCoverage, vec2(vUV.x, 1.0-vUV.y)).a <= 0.5)
    {
        oHDR = vec4(environmentAmbient, 1.0);
        return;
    }
    vec3 direct = texture(uSelectedDirect, vec2(vUV.x, 1.0-vUV.y)).rgb;
    vec3 emissive = texture(uEmissive, vec2(vUV.x, 1.0-vUV.y)).rgb;
    vec4 optical = (uHasOpticalContribution != 0) ? texture(uOpticalContribution, vec2(vUV.x, 1.0-vUV.y)) : vec4(0.0, 0.0, 0.0, 1.0);
#if GI_ON
    oHDR = vec4(emissive + optical.a * (direct + texture(uGIRadiance, vec2(vUV.x, 1.0-vUV.y)).rgb) + optical.rgb, 1.0);
#else
    oHDR = vec4(emissive + optical.a * (environmentAmbient + direct) + optical.rgb, 1.0);
#endif
}
