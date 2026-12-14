#version 450
layout(location=0) in vec2 corner;
layout(location=1) in vec4 box;
layout(location=2) in vec4 tint;
layout(location=3) in vec4 radii;
layout(location=4) in vec4 shape;
layout(location=5) in vec4 uvRect;
layout(location=6) in vec4 clipRect;
layout(std140) uniform VSParams { vec2 uViewport; vec2 uPixelSize; };

layout(location=0) out vec2 p;
layout(location=1) out vec2 uv;
layout(location=2) flat out vec2 extent;
layout(location=3) flat out vec4 color;
layout(location=4) flat out vec4 radius;
layout(location=5) flat out vec4 params;
layout(location=6) flat out vec4 clip;

void main() {
    extent = 0.5 * box.zw;
    // The border straddles the signed edge. Leave room for both it and AA.
    vec2 pad = shape.x < 3.0 ? 0.5 * (shape.y + uPixelSize) : vec2(0.0);
    p = (2.0 * corner - 1.0) * (extent + pad);
    vec2 center = box.xy + extent;
    vec2 ndc = (center + p) / uViewport * 2.0 - 1.0;
    gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);
    uv = mix(uvRect.xy, uvRect.zw, corner);
    color = tint;
    radius = radii;
    params = shape;
    clip = clipRect - center.xyxy;
}
