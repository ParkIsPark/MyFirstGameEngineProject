#version 450
layout(local_size_x=16, local_size_y=8) in;
uniform sampler2D uHistogram, uHistory;
layout(rgba32f) uniform writeonly image2D uExposure;
layout(std140) uniform EyeParams {
    vec4 uRangeSpeed; // MinEV, MaxEV, SpeedUp, SpeedDown
    vec3 uFrame;      // Delta seconds, bias in stops, history valid
};
shared vec4 partial[128];
shared float bins[64];
void main()
{
    ivec2 extent = textureSize(uHistogram, 0);
    int lane = int(gl_LocalInvocationIndex);
    int column = lane % 16;
    vec4 sum = vec4(0);
    int tilesX = extent.x / 16;
    for (int tile = lane / 16; tile < tilesX * extent.y; tile += 8) {
        ivec2 p = ivec2((tile % tilesX) * 16 + column, tile / tilesX);
        sum += texelFetch(uHistogram, p, 0);
    }
    partial[lane] = sum;
    barrier();
    if (lane < 16) {
        for (int i = 16; i < 128; i += 16) sum += partial[lane+i];
        for (int i = 0; i < 4; ++i) bins[lane*4+i] = sum[i];
    }
    barrier();
    if (lane != 0) return;
    float total = 0.0;
    for (int i = 0; i < 64; ++i) total += bins[i];
    // Integrate the middle 80%, including fractional boundary bins.
    float cursor = 0.0, weightedLog = 0.0, retained = 0.0;
    for (int i = 0; i < 64; ++i) {
        float end = cursor + bins[i];
        float weight = max(0.0, min(end, total * 0.9) - max(cursor, total * 0.1));
        weightedLog += weight * (float(i) * (30.0/63.0) - 10.0);
        retained += weight;
        cursor = end;
    }
    float ev = retained > 0.0 ? weightedLog / retained - log2(0.18) : uRangeSpeed.x;
    float target = clamp(ev, uRangeSpeed.x, uRangeSpeed.y);
    float adapted = target;
    // A camera cut or a fixed EV bypasses adaptation. Otherwise changes
    // to the range affect the target only, so the old EV can ease into it.
    if (uFrame.z > 0.0 && uRangeSpeed.x < uRangeSpeed.y) {
        float old = texelFetch(uHistory, ivec2(0), 0).y;
        float delta = target - old;
        float speed = delta > 0.0 ? uRangeSpeed.z : uRangeSpeed.w;
        const float transition = 1.5;
        if (abs(delta) > transition) {
            adapted = old + sign(delta) * min(abs(delta), uFrame.x * speed);
        } else if (speed > 0.0) {
            // UE matches the linear slope at the transition using a 60 Hz step.
            const float eps = 1.0 / 60.0;
            float startTime = transition / max(speed, 0.001);
            float stepFactor = 1.0 - exp2(-eps * speed);
            float m = eps / (max(stepFactor, 1e-8) * startTime);
            adapted = old + delta * (1.0 - exp2(-uFrame.x * speed)) * m;
        } else {
            adapted = old;
        }
    }
    imageStore(uExposure, ivec2(0), vec4(exp2(uFrame.y - adapted), adapted, target, 1.0));
}
