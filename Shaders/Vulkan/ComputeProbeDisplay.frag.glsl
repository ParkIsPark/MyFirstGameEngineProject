#version 450
layout(location=0) out vec4 outputColor;
uniform sampler2D uInput;
void main() { outputColor=texelFetch(uInput,ivec2(0),0); }
