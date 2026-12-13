#version 450
layout(std140) uniform FSParams { ivec2 uDirection; int uStep; int uAtrous; };
layout(location=0) in vec2 vUV;
layout(location=0) out vec4 oColor;
uniform sampler2D uInput,uDepth,uGeometricNormal;
uniform usampler2D uIdentity;
float edgeWeight(ivec2 center,ivec2 samplePixel){
 uvec2 ci=texelFetch(uIdentity,center,0).rg,si=texelFetch(uIdentity,samplePixel,0).rg;
 if(ci.x==0u)return all(equal(center,samplePixel))?1.:0.;
 if(any(notEqual(ci,si)))return 0.;
 // Keep the bypass marker local through both separable shadow passes.
 if(uAtrous==0 && texelFetch(uInput,samplePixel,0).a<0.)return 0.;
 float cd=texelFetch(uDepth,center,0).r,sd=texelFetch(uDepth,samplePixel,0).r;
 if(abs(sd-cd)>max(.01,.02*abs(cd)))return 0.;
 vec3 cn=normalize(texelFetch(uGeometricNormal,center,0).xyz),sn=normalize(texelFetch(uGeometricNormal,samplePixel,0).xyz);
 float nd=dot(cn,sn);if(nd<.8)return 0.;return pow(nd,32.);
}
void main(){
 ivec2 size=textureSize(uInput,0),p=clamp(ivec2(vec2(vUV.x,1.0-vUV.y)*vec2(size)),ivec2(0),size-1);
 // Parallel terraces share a normal and identity. Filtering hard visibility
 // across a step would copy its shadow onto the unoccluded upper surface.
 vec4 center = texelFetch(uInput,p,0);
 if (center.a < 0.) { oColor = center; return; }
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
