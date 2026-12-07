#version 450
layout(local_size_x=1,local_size_y=1,local_size_z=1) in;
layout(std430) readonly buffer VectorData { vec4 values[]; } vectorData;
layout(std430) readonly buffer ScalarData { float values[]; } scalarData;
layout(std140) uniform ProbeUniforms { vec3 offsets[2]; float scale; ivec2 uDirection; mat3 transform; };
uniform usampler2D uIdentity;
uniform sampler2DArray uFallbackArray;
layout(rgba16f) uniform writeonly image2D uOutput;
layout(rgba16f) uniform writeonly image2D uUnused;
void main() {
    vec4 value=vectorData.values[0];
    value+=vec4(scalarData.values[0]+float(texelFetch(uIdentity,ivec2(0),0).x),offsets[0].y,offsets[1].z,scale);
    value.xy+=vec2(uDirection);
    value.x+=transform[2][2];
    value.w+=texture(uFallbackArray,vec3(0.5,0.5,0.0)).r-1.0;
    if (uDirection.x<0) imageStore(uUnused,ivec2(0),value);
    imageStore(uOutput,ivec2(gl_GlobalInvocationID.xy),value);
}
