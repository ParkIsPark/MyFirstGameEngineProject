#version 450
#extension GL_GOOGLE_include_directive : require
#include "ShadingModels.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 oValue;

void main()
{
    const float roughness[4] = float[4](0.045, 0.3, 0.5, 1.0);
    int column = int(vUV.x * 24.0);
    int sampleIndex = column % 8;
    float level = float(column / 8) * 0.5;
    PhongMaterial phong = pbrToPhong(vec3(0.6, 0.2, 0.8), float(sampleIndex % 2),
                                    roughness[sampleIndex / 2], 0.35, 0.62, level);
    int field = int(gl_FragCoord.y);
    if (field == 0) oValue = vec4(phong.kd, phong.shininess);
    else if (field == 1) oValue = vec4(phong.ks, phong.microOcclusion);
    else if (field == 2) oValue = vec4(phong.ka, 0.0);
    else if (field == 3) oValue = vec4(phong.km, 0.0);
    else if (field == 4 || field == 5) {
        vec3 N = vec3(0.0, 0.0, 1.0);
        float NoH = field == 4 ? 1.0 : 0.995;
        vec3 L = vec3(sqrt(1.0 - NoH * NoH), 0.0, NoH);
        vec3 diffuse, specular;
        PhongBxDF(phong, N, L, L, vec3(1.0), true, diffuse, specular);
        oValue = vec4(specular, 0.0);
    } else if (field == 6) {
        float blinn = D_Blinn(1.0, 0.0);
        float ggx = D_GGX(1.0, 0.0);
        oValue = vec4(blinn / D_Blinn(1.0, 0.045), ggx / D_GGX(1.0, 0.045),
                      G_CookTorrance(0.0, 1.0, 1.0, 0.0),
                      G_CookTorrance(1.0, 0.0, 1.0, 1.0) + G_CookTorrance(1.0, 1.0, 0.0, 1.0));
    } else if (field >= 13) {
        vec3 N = vec3(0.0, 0.0, 1.0), diffuse, specular;
        float radius = field == 13 ? 2.0 : (field == 14 ? 0.0 : 4.0);
        evaluatePointLight(vec3(0.0), N, N, phong, vec3(0.0, 0.0, 2.0),
                           vec3(1.0), radius, true, diffuse, specular);
        oValue = vec4(diffuse + specular, 0.0);
    } else {
        PbrMaterial pbr = makePbrMaterial(vec3(0.6, 0.2, 0.8), float(sampleIndex % 2),
                                          roughness[sampleIndex / 2], 0.35, 0.62, level);
        vec3 N = vec3(0.0, 0.0, 1.0);
        int angle = (field - 7) % 3;
        float NoV = angle == 0 ? 1.0 : (angle == 1 ? 0.5 : 0.25);
        if (field >= 10) {
            oValue = vec4(pbrReflectionBlend(pbr, 1.0) * pbrMirrorWeight(pbr, NoV), 0.0);
            return;
        }
        vec3 V = vec3(sqrt(1.0 - NoV * NoV), 0.0, NoV);
        vec3 L = angle == 1 ? reflect(-V, N) : V;
        vec3 diffuse, specular;
        CookTorranceBxDF(pbr, N, L, V, vec3(2.0), diffuse, specular);
        oValue = vec4(diffuse + specular, 0.0);
    }
}
