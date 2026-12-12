#version 450
#extension GL_GOOGLE_include_directive : require
#include "ShadingModels.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 oValue;

void main()
{
    const float roughness[4] = float[4](0.045, 0.3, 0.5, 1.0);
    int sampleIndex = int(vUV.x * 8.0);
    PhongMaterial phong = pbrToPhong(vec3(0.6, 0.2, 0.8), float(sampleIndex % 2),
                                    roughness[sampleIndex / 2], 0.35, 0.62);
    int field = int(gl_FragCoord.y);
    if (field == 0) oValue = vec4(phong.kd, phong.shininess);
    else if (field == 1) oValue = vec4(phong.ks, phong.microOcclusion);
    else if (field == 2) oValue = vec4(phong.ka, 0.0);
    else if (field == 3) oValue = vec4(phong.km, 0.0);
    else {
        vec3 N = vec3(0.0, 0.0, 1.0);
        vec3 diffuse, specular;
        PhongBxDF(phong, N, N, N, vec3(1.0), true, diffuse, specular);
        oValue = vec4(specular, 0.0);
    }
}
