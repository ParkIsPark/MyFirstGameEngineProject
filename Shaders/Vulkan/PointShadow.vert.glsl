#version 450
layout(location = 0) in vec3 aPosition;
layout(location = 3) in mat4 aModel;
layout(std140) uniform VSParams { mat4 uShadowMatrix; };
void main() { gl_Position = uShadowMatrix * aModel * vec4(aPosition, 1.0); }
