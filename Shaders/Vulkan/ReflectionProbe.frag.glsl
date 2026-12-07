#version 450
uniform SharedBlock { vec4 value; } sharedData;
uniform sampler2D fragmentExtra;
layout(push_constant) uniform Parameters { layout(offset = 64) vec4 tint; } parameters;
layout(location = 0) out vec4 color;
void main() { color = sharedData.value * texture(fragmentExtra, vec2(.5)) * parameters.tint; }
