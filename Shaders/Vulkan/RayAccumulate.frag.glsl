#version 450
layout(std140) uniform FSParams { float uCurrentWeight; int uReset; };
layout(location=0) in vec2 vUV;
layout(location=0) out vec4 oColor;
uniform sampler2D uCurrent, uHistory;
void main() {
    vec2 uv=vec2(vUV.x,1.0-vUV.y);
    vec4 c=texture(uCurrent,uv);
    oColor=uReset!=0 ? c : mix(texture(uHistory,uv),c,uCurrentWeight);
}
