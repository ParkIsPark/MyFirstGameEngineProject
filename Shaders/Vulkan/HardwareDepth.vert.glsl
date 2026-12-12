#version 450
invariant gl_Position;
layout(location = 0) in vec3 aPosition;
layout(location = 3) in mat4 aModel;
layout(std140) uniform VSParams { mat4 uViewProjection; };
void main()
{
    gl_Position = uViewProjection * (aModel * vec4(aPosition, 1.0));
}
