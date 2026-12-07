#version 450
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inColor;
layout(location = 0) out vec3 color;
layout(push_constant) uniform Parameters { mat4 uViewProj; mat4 uModel; } parameters;
void main() {
    gl_Position = parameters.uViewProj * parameters.uModel * vec4(inPosition, 1.0);
    color = inColor;
}
