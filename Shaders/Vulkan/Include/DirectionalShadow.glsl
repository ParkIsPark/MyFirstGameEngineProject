uniform sampler2D uSunShadow;

float directionalShadow(vec3 position, vec3 normal, vec3 L)
{
    vec3 N = normalize(normal);
    float cosine = clamp(dot(N, L), 0.0, 1.0);
    float slope = sqrt(max(1.0 - cosine * cosine, 0.0));
    vec3 receiver = position + N * (0.65 * uSunTexel * slope);
    vec3 clip = (uSunMatrix * vec4(receiver, 1.0)).xyz;
    if (any(greaterThan(abs(clip.xy), vec2(1.0))) || clip.z <= 0.0 || clip.z >= 1.0)
        return 1.0;

    // Compare at each tap's receiver-plane depth. This keeps the constant
    // bias small even when the ground slopes steeply in light space.
    int size = textureSize(uSunShadow, 0).x;
    // The Vulkan 2D viewport has negative height.
    vec2 pixel = (clip.xy * vec2(0.5, -0.5) + 0.5) * float(size);
    vec2 gradient = (mat3(uSunMatrix) * N).xy * (0.5 * float(size) * uSunTexel);
    gradient.y = -gradient.y;
    gradient *= uSunTexel * uSunDepthScale / max(cosine, 0.05);
    float bias = max(2.0 / 16777215.0, 0.15 * uSunTexel * uSunDepthScale);
    const ivec2 offsets[5] = ivec2[5](ivec2(0), ivec2(1,0), ivec2(-1,0), ivec2(0,1), ivec2(0,-1));
    float visible = 0.0;
    for (int k = 0; k < 5; ++k) {
        ivec2 tap = clamp(ivec2(pixel) + offsets[k], ivec2(0), ivec2(size - 1));
        float expected = clip.z + dot(gradient, vec2(tap) + 0.5 - pixel);
        visible += expected - bias <= texelFetch(uSunShadow, tap, 0).r ? 1.0 : 0.0;
    }
    return visible * 0.2;
}
