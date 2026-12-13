#version 450
// Each workgroup owns one 32x32 tile and writes all 64 counts, so the
// pooled image never needs a separate clear or cross-group atomics.
layout(local_size_x=16, local_size_y=8) in;
uniform sampler2D uScene;
layout(rgba32f) uniform writeonly image2D uHistogram;
shared uint bins[64];
void main()
{
    uint lane = gl_LocalInvocationIndex;
    if (lane < 64u) bins[lane] = 0u;
    barrier();
    ivec2 size = textureSize(uScene, 0);
    ivec2 base = ivec2(gl_WorkGroupID.xy) * 32 + ivec2(gl_LocalInvocationID.xy);
    for (int y = 0; y < 32; y += 8) for (int x = 0; x < 32; x += 16) {
        ivec2 p = base + ivec2(x,y);
        if (any(greaterThanEqual(p, size))) continue;
        // UE r.AutoExposure.LuminanceMethod=0, extended log range [-10,20].
        float luma = dot(texelFetch(uScene, p, 0).rgb, vec3(1.0/3.0));
        if (!(luma > 0.0)) continue;
        float b = clamp((log2(luma) + 10.0) * (63.0/30.0), 0.0, 63.0);
        uint i = uint(b);
        // Linear bucket interpolation, 12-bit fixed point. UE ignores bin 0.
        uint upper = uint(round(fract(b) * 4096.0));
        if (i != 0u) atomicAdd(bins[i], 4096u - upper);
        if (upper != 0u) atomicAdd(bins[i+1u], upper);
    }
    barrier();
    if (lane < 16u) {
        uint i = lane * 4u;
        vec4 counts = vec4(bins[i], bins[i+1u], bins[i+2u], bins[i+3u]);
        imageStore(uHistogram, ivec2(gl_WorkGroupID.xy) * ivec2(16,1) + ivec2(lane,0), counts / 4096.0);
    }
}
