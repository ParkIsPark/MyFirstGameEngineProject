#version 450
layout(location = 0) in vec2 vUV;
uniform sampler2D uPositionCoverage;
uniform sampler2D uEmissive;
uniform sampler2D uOpticalContribution;
layout(location = 0) out vec4 oSceneColor;

void main()
{
    vec2 uv = vec2(vUV.x, 1.0-vUV.y);
    if (texture(uPositionCoverage, uv).a <= 0.5)
    {
        oSceneColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec4 optical = texture(uOpticalContribution, uv);
    vec3 emissive = texture(uEmissive, uv).rgb;
    // The destination already contains emissive. Restore the share removed by
    // the optical destination factor so only indirect and direct light fade.
    oSceneColor = vec4(optical.rgb + (1.0 - optical.a) * emissive, optical.a);
}
