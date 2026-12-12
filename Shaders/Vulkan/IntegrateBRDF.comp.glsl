#version 450
#extension GL_GOOGLE_include_directive : require
#include "IBLSampling.glsl"

layout(local_size_x=8, local_size_y=8) in;
layout(rgba16f) uniform writeonly image2D oLUT;

void main()
{
    ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
    ivec2 size = imageSize(oLUT);
    if (any(greaterThanEqual(pixel, size))) return;
    vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
    float NoV = uv.x;
    vec3 V = vec3(sqrt(1.0 - NoV * NoV), 0.0, NoV);

    vec2 integral = vec2(0.0);
    const uint sampleCount = 1024;
    for (uint i = 0; i < sampleCount; ++i) {
        vec3 H = sampleGGX(hammersley(i, sampleCount), uv.y);
        float VoH = clamp(dot(V, H), 0.0, 1.0);
        float NoL = reflect(-V, H).z;
        if (NoL <= 0.0 || VoH <= 0.0) continue;
        // The half-vector PDF D*NoH and the reflection Jacobian cancel D
        // and leave G*VoH/(NoV*NoH) after multiplying by the cosine.
        float weight = G_CookTorrance(H.z, NoV, NoL, VoH) * VoH / (NoV * H.z);
        float grazing = F_Schlick(vec3(0.0), VoH).x;
        integral += vec2(1.0 - grazing, grazing) * weight;
    }
    imageStore(oLUT, pixel, vec4(integral / float(sampleCount), 0.0, 1.0));
}
