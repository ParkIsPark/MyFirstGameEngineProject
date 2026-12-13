uniform sampler2D uSunShadow;

float directionalShadow(vec3 position, vec3 normal, vec3 L, float heightRange)
{
    vec3 N = normalize(normal);
    float cosine = clamp(dot(N, L), 0.0, 1.0);
    float slope = sqrt(max(1.0 - cosine * cosine, 0.0));
    // A five-tap footprint can straddle several displaced facets. Offset
    // along the actual facet normal, bounding the extra bias by the relief
    // when the map resolution is low or the displacement is shallow.
    bool displaced = heightRange > 0.0;
    float normalOffset = 0.65 * uSunTexel * slope;
    if (displaced) normalOffset = max(normalOffset, min(2.0 * uSunTexel, 0.5 * heightRange));
    vec3 receiver = position + N * normalOffset;
    vec3 clip = (uSunMatrix * vec4(receiver, 1.0)).xyz;
    if (any(greaterThan(abs(clip.xy), vec2(1.0))) || clip.z <= 0.0 || clip.z >= 1.0)
        return 1.0;

    // Compare at each tap's receiver-plane depth. This keeps the constant
    // bias small even when the ground slopes steeply in light space.
    int size = textureSize(uSunShadow, 0).x;
    vec2 pixel = (clip.xy * 0.5 + 0.5) * float(size);
    vec2 gradient = (mat3(uSunMatrix) * N).xy * (0.5 * float(size) * uSunTexel);
    gradient *= uSunTexel * uSunDepthScale / max(cosine, displaced ? 0.65 : 0.05);
    float bias = max(2.0 / 16777215.0, 0.15 * uSunTexel * uSunDepthScale);
    // Limit depth correction to the relief projected along the light ray.
    // Bound both slope terms near grazing incidence to preserve contacts.
    if (displaced) {
        float tangent = slope / max(cosine, 0.1);
        float correction = uSunTexel * (4.0 + min(3.0 * tangent, 6.0));
        bias += min(correction, heightRange / max(cosine, 0.5)) * uSunDepthScale;
    }
    const ivec2 offsets[5] = ivec2[5](ivec2(0), ivec2(1,0), ivec2(-1,0), ivec2(0,1), ivec2(0,-1));
    float visible = 0.0;
    for (int k = 0; k < 5; ++k) {
        ivec2 tap = clamp(ivec2(pixel) + offsets[k], ivec2(0), ivec2(size - 1));
        float expected = clip.z + dot(gradient, vec2(tap) + 0.5 - pixel);
        visible += expected - bias <= texelFetch(uSunShadow, tap, 0).r ? 1.0 : 0.0;
    }
    return visible * 0.2;
}
