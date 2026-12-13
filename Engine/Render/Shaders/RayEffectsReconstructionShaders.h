#pragma once

namespace RayEffectsReconstructionShaders
{
inline constexpr const char* FullscreenVertex = R"GLSL(#version 330 core
out vec2 vUV;
void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);vUV=p;gl_Position=vec4(p*2.0-1.0,0,1);}
)GLSL";

inline constexpr const char* History = R"GLSL(
uniform mat4 uPrevViewProj;
uniform sampler2D uPrevDepth, uPrevNormal;
uniform usampler2D uPrevIdentity;

bool finiteRaySample(vec4 value) {
    return !any(isnan(value)) && !any(isinf(value));
}

bool validRayNormal(vec3 n) {
    return finiteRaySample(vec4(n, 0.0)) && dot(n, n) > 1e-8;
}

// Leave FP16 headroom for filtering bright emitters.
vec4 storeGI(vec3 value) {
    return finiteRaySample(vec4(value, 1.0)) ? vec4(clamp(value, 0.0, 60000.0), 1.0) : vec4(0.0);
}

// Use one nearest texel for all tests and the subsequent fetch. Bilinear
// history would mix an untested neighbour across a disocclusion boundary.
bool previousPixel(vec3 world, vec3 normal, uvec2 ids, out ivec2 pixel)
{
    vec4 clip = uPrevViewProj * vec4(world, 1.0);
    if (!finiteRaySample(clip) || clip.w <= 0.0 || ids.x == 0u) return false;
    vec3 ndc = clip.xyz / clip.w;
    vec2 uv = ndc.xy * vec2(0.5) + 0.5;
    float z = ndc.z * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0))) || any(greaterThanEqual(uv, vec2(1))) ||
        z < 0.0 || z > 1.0) return false;
    ivec2 size = textureSize(uPrevDepth, 0);
    pixel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    if (any(notEqual(texelFetch(uPrevIdentity, pixel, 0).rg, ids))) return false;
    // Perspective depth is affine in 1/distance. Allow ~1% relative
    // difference plus a few D24 quantization steps at the far plane.
    float depth = texelFetch(uPrevDepth, pixel, 0).r;
    if (abs(depth - z) > max(0.0000005, 0.01 * (1.0 - z))) return false;
    return dot(normalize(texelFetch(uPrevNormal, pixel, 0).xyz), normal) >= 0.95;
}
)GLSL";

inline constexpr const char* AccumulateFragment = R"GLSL(
layout(location=0) out vec4 oColor;
uniform float uCurrentWeight;
uniform int uReset, uReproject;
uniform sampler2D uCurrent, uHistory, uPositionCoverage, uShadingNormal;
uniform usampler2D uIdentity;
void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 current = texelFetch(uCurrent, pixel, 0);
    if (!finiteRaySample(current)) { oColor = vec4(0.0); return; }
    oColor = current;
    if (uReset != 0 || uCurrentWeight >= 1.0) return;
    ivec2 previous = pixel;
    if (uReproject != 0) {
        vec4 position = texelFetch(uPositionCoverage, pixel, 0);
        if (position.a <= 0.5 || !previousPixel(position.xyz,
                normalize(texelFetch(uShadingNormal, pixel, 0).xyz),
                texelFetch(uIdentity, pixel, 0).rg, previous)) return;
    }
    vec4 history = texelFetch(uHistory, previous, 0);
    if (!finiteRaySample(history) || current.a < 0.0 || history.a < 0.0) return;
    // Zero coverage marks a discarded GI sample. Start fresh on recovery.
    if (history.a == 0.0 && current.a > 0.0) return;
    oColor = mix(history, current, uCurrentWeight);
}
)GLSL";

inline constexpr const char* EdgeAwareFragment = R"GLSL(#version 330 core
in vec2 vUV;layout(location=0)out vec4 oColor;
uniform sampler2D uInput,uDepth,uGeometricNormal;uniform usampler2D uIdentity;
uniform ivec2 uDirection;uniform int uStep,uAtrous;
float edgeWeight(ivec2 center,ivec2 samplePixel){
 uvec2 ci=texelFetch(uIdentity,center,0).rg,si=texelFetch(uIdentity,samplePixel,0).rg;
 if(ci.x==0u)return all(equal(center,samplePixel))?1.:0.;
 if(any(notEqual(ci,si)))return 0.;
 float cd=texelFetch(uDepth,center,0).r,sd=texelFetch(uDepth,samplePixel,0).r;
 if(abs(sd-cd)>max(.01,.02*abs(cd)))return 0.;
 vec3 cn=normalize(texelFetch(uGeometricNormal,center,0).xyz),sn=normalize(texelFetch(uGeometricNormal,samplePixel,0).xyz);
 float nd=dot(cn,sn);if(nd<.8)return 0.;return pow(nd,32.);
}
void main(){
 ivec2 size=textureSize(uInput,0),p=clamp(ivec2(vUV*vec2(size)),ivec2(0),size-1);
 vec4 sum=vec4(0);float total=0.;
 if(uAtrous!=0){
  const float k[3]=float[3](.375,.25,.0625);
  for(int y=-2;y<=2;++y)for(int x=-2;x<=2;++x){ivec2 q=clamp(p+ivec2(x,y)*uStep,ivec2(0),size-1);float w=k[abs(x)]*k[abs(y)]*edgeWeight(p,q);sum+=texelFetch(uInput,q,0)*w;total+=w;}
 }else{
  const float k[3]=float[3](.375,.25,.0625);
  for(int i=-2;i<=2;++i){ivec2 q=clamp(p+uDirection*i*uStep,ivec2(0),size-1);float w=k[abs(i)]*edgeWeight(p,q);sum+=texelFetch(uInput,q,0)*w;total+=w;}
 }
 oColor=total>0.?sum/total:texelFetch(uInput,p,0);
}
)GLSL";
} // namespace RayEffectsReconstructionShaders
