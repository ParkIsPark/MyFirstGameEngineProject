#version 450
layout(std140) uniform FSParams {
    int uHasSky;
    int uDepthView;
    vec3 uCameraRight;
    vec3 uCameraUp;
    vec3 uCameraBackward;
    vec4 uFrustum;
    float uNearDistance;
    vec3 uSkyHorizon;
    vec3 uSkyZenith;
    float uSkyExponent;
};
layout(location=0) in vec2 vUV; layout(location=0) out vec4 oHDR;
uniform sampler2D uSky; uniform sampler2D uDepth;  
    
  

vec3 forwardSky(vec3 direction) {
 if ((uHasSky == 0)) { float k=pow(clamp(direction.y*0.5+0.5,0.0,1.0),max(uSkyExponent,0.01)); return mix(uSkyHorizon,uSkyZenith,k); }
 vec3 d=normalize(direction); float u=atan(d.z,d.x)*0.1591549431+0.5; float v=asin(clamp(d.y,-1.0,1.0))*0.3183098862+0.5;
 return texture(uSky,vec2(u,v)).rgb;
}

void main() {
 if (uDepthView != 0) { float value=clamp(1.0-texture(uDepth,vec2(vUV.x, 1.0-vUV.y)).r,0.0,1.0); oHDR=vec4(vec3(value),1.0); return; }
 float x=mix(uFrustum.x,uFrustum.y,vUV.x); float y=mix(uFrustum.z,uFrustum.w,vUV.y);
 vec3 ray=uNearDistance<0.0 ? -uCameraBackward : normalize(-uNearDistance*uCameraBackward+x*uCameraRight+y*uCameraUp); oHDR=vec4(forwardSky(ray),1.0);
}
