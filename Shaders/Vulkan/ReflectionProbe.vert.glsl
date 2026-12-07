#version 450
uniform SharedBlock { vec4 value; } sharedData;
uniform VertexExtra { vec4 offset; } vertexExtra;
void main() { gl_Position = sharedData.value + vertexExtra.offset; }
