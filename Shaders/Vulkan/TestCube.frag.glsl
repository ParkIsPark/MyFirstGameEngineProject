#version 450
#ifndef DEPTH_AS_COLOR
#define DEPTH_AS_COLOR 0
#endif
layout(location = 0) in vec3 color;
layout(location = 0) out vec4 outColor;
void main() {
#if DEPTH_AS_COLOR
    // With a perspective projection clip w is proportional to view depth.
    // Use the same 100-unit display range in the GL comparison shader.
    float linearDepth = clamp(1.0 / (100.0 * gl_FragCoord.w), 0.0, 1.0);
    outColor = vec4(vec3(linearDepth), 1.0);
#else
    outColor = vec4(color, 1.0);
#endif
}
