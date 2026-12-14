#version 450
layout(location=0) in vec2 p;
layout(location=1) in vec2 uv;
layout(location=2) flat in vec2 extent;
layout(location=3) flat in vec4 color;
layout(location=4) flat in vec4 radius;
layout(location=5) flat in vec4 params;
layout(location=6) flat in vec4 clip;
layout(location=0) out vec4 outColor;
uniform sampler2D uTexture;

float roundedBox(float limit) {
    vec2 pair = p.y < 0.0 ? radius.xy : radius.wz;
    float r = clamp(p.x < 0.0 ? pair.x : pair.y, 0.0, limit);
    vec2 q = abs(p) - extent + r;
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - r;
}

void main() {
    int kind = int(params.x);
    vec4 c = color;
    if (any(lessThan(p, clip.xy)) || any(greaterThanEqual(p, clip.zw))) c.a = 0.0;
    if (kind >= 3) {
        vec4 texel = texture(uTexture, uv);
        if (kind == 4) c.a *= texel.r;
        else c *= texel;
    } else {
        float outer = min(extent.x, extent.y);
        float d = roundedBox(outer);
        if (kind == 1) d = length(p) - outer;
        if (kind == 2) {
            float inner = clamp(params.z, 0.0, outer);
            d = abs(length(p) - (outer + inner) * 0.5) - (outer - inner) * 0.5;
            // Clockwise from twelve o'clock. Intersect the ring with a wedge.
            if (params.w <= 0.0) c.a = 0.0;
            if (params.w < 1.0) {
                float end = params.w * 6.28318530718;
                float endDistance = dot(p, vec2(cos(end), sin(end)));
                d = max(d, params.w <= 0.5 ? max(-p.x, endDistance) : min(-p.x, endDistance));
            }
        }
        if (params.y > 0.0) d = abs(d) - params.y * 0.5;
        // Reversing smoothstep edges directly is undefined in GLSL.
        float halfPixel = 0.5 * max(fwidth(d), 1e-5);
        c.a *= 1.0 - smoothstep(-halfPixel, halfPixel, d);
    }
    outColor = vec4(c.rgb * c.a, c.a);
}
