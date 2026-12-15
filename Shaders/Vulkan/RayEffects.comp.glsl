#version 450
#extension GL_GOOGLE_include_directive : require
#include "ShadingModels.glsl"
#include "IBLSampling.glsl"
#if SHADING_PBR
#include "EnvironmentLighting.glsl"
#endif
layout(std140) uniform RayUniforms {
    int uDoShadows,uDoGI,uDoReflections,uDoTranslucency,uHasSky;
#if SHADING_PBR
    int uHasIBL;
#endif
    ivec2 uOutputSize;
    int uInstanceCount,uGISamples,uGIBounces,uShadowSamples,uPrimaryOpticsBase,uPrimaryMaterialCount,uFrameIndex;
    float uGIStrength,uReflectionStrength,uShadowSoftness,uSkyExponent,uAmbientStrength;
    vec3 uEye,uEnvironmentTint,uSkyHorizon,uSkyZenith;
    vec3 uCameraBackward; int uOrthographic;
    int uLightCount, uPointLightCount, uSunShadowIndex;
    vec3 uLightPositions[16],uLightSources[16],uLightRadii[16];
    mat4 uPrevViewProj;
    int uHasPrevGI, uOpticsFrameIndex;
};
#include "RayHistory.glsl"
uniform sampler2D uPrevGI;
layout(local_size_x=8,local_size_y=8,local_size_z=1)in;
layout(rgba16f)uniform writeonly image2D oShadowMask;
layout(rgba16f)uniform writeonly image2D oGIRadiance;
layout(rgba16f)uniform writeonly image2D oOpticalContribution;
layout(std430)readonly buffer Triangles{vec4 triangles[];};
layout(std430)readonly buffer BLASNodes{vec4 blasNodes[];};
layout(std430)readonly buffer BLASIndices{float blasIndices[];};
layout(std430)readonly buffer Instances{vec4 instances[];};
layout(std430)readonly buffer TLASNodes{vec4 tlasNodes[];};
layout(std430)readonly buffer TLASIndices{float tlasIndices[];};
layout(std430)readonly buffer InstanceIdentities{uvec4 instanceIdentities[];};
layout(std430)readonly buffer Materials{vec4 materials[];};
uniform sampler2D uPositionCoverage,uGeometricNormal,uShadingNormal,uBaseColorRoughness,uMaterialProperties,uSky;
uniform usampler2D uIdentity;uniform sampler2DArray uMaterialAtlas;

const int MAX_LIGHTS=16;
vec3 sky(vec3 d){d=normalize(d);if((uHasSky != 0)){float longitude=(d.x==0.&&d.z==0.)?0.:atan(d.z,d.x);float u=longitude*.1591549431+.5,v=asin(clamp(d.y,-1.,1.))*.3183098862+.5;return textureLod(uSky,vec2(u,v),0.).rgb*uEnvironmentTint;}float k=pow(clamp(d.y*.5+.5,0.,1.),max(uSkyExponent,.01));return mix(uSkyHorizon,uSkyZenith,k)*uEnvironmentTint;}
vec4 ir0(int i){return instances[i*7];}vec4 ir1(int i){return instances[i*7+1];}vec4 ir2(int i){return instances[i*7+2];}vec4 ioff(int i){return instances[i*7+4];}vec3 imin(int i){return instances[i*7+5].xyz;}bool iclosed(int i){return instances[i*7+5].w>.5;}vec3 imax(int i){return instances[i*7+6].xyz;}bool icasters(int i){return instances[i*7+6].w>.5;}uvec4 iid(int i){return instanceIdentities[i];}vec4 tt(int t,int x){return triangles[t*10+x];}vec3 tp(int t,int c){return tt(t,c).xyz;}
int mi(int i,int t){uvec4 q=iid(i);uint s=q.w!=0u?0u:floatBitsToUint(tt(t,6).x);if(s>=q.z)s=0u;return int(q.y+s);}uint mid(int i,int t){return floatBitsToUint(materials[mi(i,t)*8+2].w);}vec4 po(uint id,int x){if(id==0u||id>uint(uPrimaryMaterialCount))return x==0?vec4(1,1,1,1):vec4(1.52,1,0,1);return materials[uPrimaryOpticsBase+(int(id)-1)*2+x];}vec4 so(int m,int x){return materials[m*8+6+x];}
vec3 xp(vec4 a,vec4 b,vec4 c,vec3 p){return vec3(dot(a.xyz,p)+a.w,dot(b.xyz,p)+b.w,dot(c.xyz,p)+c.w);}vec3 xd(vec4 a,vec4 b,vec4 c,vec3 d){return vec3(dot(a.xyz,d),dot(b.xyz,d),dot(c.xyz,d));}vec3 xn(vec4 a,vec4 b,vec4 c,vec3 n){return normalize(vec3(a.x*n.x+b.x*n.y+c.x*n.z,a.y*n.x+b.y*n.y+c.y*n.z,a.z*n.x+b.z*n.y+c.z*n.z));}
bool slab(vec3 ro,vec3 rd,vec3 mn,vec3 mx,float mt){vec3 s=vec3(abs(rd.x)<1e-8?(rd.x<0.?-1e-8:1e-8):rd.x,abs(rd.y)<1e-8?(rd.y<0.?-1e-8:1e-8):rd.y,abs(rd.z)<1e-8?(rd.z<0.?-1e-8:1e-8):rd.z);vec3 a=(mn-ro)/s,b=(mx-ro)/s,en=min(a,b),ex=max(a,b);return max(max(en.x,en.y),max(en.z,0.))<=min(min(ex.x,ex.y),min(ex.z,mt));}
bool th(vec3 ro,vec3 rd,vec3 a,vec3 b,vec3 c,float mn,inout float cl,out vec2 uv){vec3 e1=b-a,e2=c-a,p=cross(rd,e2);float det=dot(e1,p);if(abs(det)<1e-8)return false;vec3 s=ro-a;float iv=1./det,u=dot(s,p)*iv;if(u<0.||u>1.)return false;vec3 q=cross(s,e1);float v=dot(rd,q)*iv,t=dot(e2,q)*iv;if(v<0.||u+v>1.||t<=mn||t>=cl)return false;cl=t;uv=vec2(u,v);return true;}
bool blas(int ins,vec3 wo,vec3 wd,float mn,uint oo,uint om,inout float cl,out int ot,out vec2 ob){vec4 a0=ir0(ins),a1=ir1(ins),a2=ir2(ins),of=ioff(ins);vec3 ro=xp(a0,a1,a2,wo),rd=xd(a0,a1,a2,wd);int nb=int(of.x+.5),tb=int(of.y+.5),ib=int(of.z+.5),st[64],sp=0;st[sp++]=0;bool hit=false;while(sp>0){int n=st[--sp];vec4 a=blasNodes[(nb+n)*2],b=blasNodes[(nb+n)*2+1];if(!slab(ro,rd,a.xyz,b.xyz,cl))continue;int cnt=int(b.w);if(cnt>0){int start=int(a.w);for(int k=0;k<cnt;++k){int tr=tb+int(blasIndices[ib+start+k]+.5);float c=cl;vec2 ba;if(th(ro,rd,tp(tr,0),tp(tr,1),tp(tr,2),mn,c,ba)){if(so(mi(ins,tr),1).z<0.)continue;uint m=mid(ins,tr);if(iid(ins).x==oo&&m==om&&c<=mn*4.)continue;cl=c;ot=tr;ob=ba;hit=true;}}}else if(sp<=62){st[sp++]=int(a.w);st[sp++]=-cnt;}}return hit;}
bool trace(vec3 ro,vec3 rd,float mn,float mx,uint oo,uint om,out float ht,out int hi,out int htr,out vec2 hb,bool shadowOnly){ht=mx;hi=-1;htr=-1;if(uInstanceCount<=0)return false;int st[32],sp=0;st[sp++]=0;while(sp>0){int n=st[--sp];vec4 a=tlasNodes[n*2],b=tlasNodes[n*2+1];if(!slab(ro,rd,a.xyz,b.xyz,ht))continue;int cnt=int(b.w);if(cnt>0){int start=int(a.w);for(int k=0;k<cnt;++k){int ins=int(tlasIndices[start+k]+.5);if(shadowOnly&&!icasters(ins))continue;if(!slab(ro,rd,imin(ins),imax(ins),ht))continue;float c=ht;int tr;vec2 ba;if(blas(ins,ro,rd,mn,oo,om,c,tr,ba)&&c<ht){ht=c;hi=ins;htr=tr;hb=ba;}}}else if(sp<=30){st[sp++]=int(a.w);st[sp++]=-cnt;}}return hi>=0;}
vec2 hitUV(int m, int t, vec2 bary)
{
    float w = 1.0 - bary.x - bary.y;
    vec2 uv = vec2(tt(t,0).w,tt(t,3).w)*w + vec2(tt(t,1).w,tt(t,4).w)*bary.x + vec2(tt(t,2).w,tt(t,5).w)*bary.y;
    vec4 meta = materials[m*8+4];
    uv *= meta.xy;
    return meta.z > 0.5 ? fract(uv) : clamp(uv, vec2(0), vec2(1));
}
vec3 sampleBaseColor(int m,int t,vec2 bary) {
    vec3 base = materials[m*8].rgb;
    float layer = materials[m*8+3].w;
    return layer < 0.0 ? base : base * textureLod(uMaterialAtlas, vec3(hitUV(m,t,bary),layer),0.0).rgb;
}
vec3 hitNormal(int instance, int triangle, vec2 bary)
{
    float w = 1.0 - bary.x - bary.y;
    vec3 localNormal = normalize(tt(triangle,3).xyz*w + tt(triangle,4).xyz*bary.x + tt(triangle,5).xyz*bary.y);
    vec3 n = xn(ir0(instance),ir1(instance),ir2(instance),localNormal);
    int material = mi(instance, triangle);
    float layer = materials[material*8+5].x;
    if (layer < 0.0) return n;
    vec4 tangent = tt(triangle,7)*w + tt(triangle,8)*bary.x + tt(triangle,9)*bary.y;
    mat3 inverseModel = transpose(mat3(ir0(instance).xyz, ir1(instance).xyz, ir2(instance).xyz));
    mat3 model = inverse(inverseModel);
    vec3 t = model * tangent.xyz;
    t = normalize(t - n * dot(n,t));
    vec3 b = cross(n,t) * sign(tangent.w) * sign(determinant(model));
    vec3 mapped = textureLod(uMaterialAtlas,vec3(hitUV(material,triangle,bary),layer),0.0).xyz * 2.0 - 1.0;
    mapped.y = -mapped.y; // green-up points toward the top image row (-V)
    return normalize(mat3(t,b,n)*mapped);
}
float glassF0(float eta)
{
    float ratio = (eta - 1.0) / (eta + 1.0);
    return ratio * ratio;
}

LightingMaterial hitMaterial(int material, int triangle, vec2 bary)
{
    vec4 pbr = materials[material*8+1];
    float roughness = materials[material*8].a;
    float layer = materials[material*8+5].y;
    if (layer >= 0.0) {
        vec3 orm = textureLod(uMaterialAtlas,vec3(hitUV(material,triangle,bary),layer),0.0).rgb;
        pbr.z *= orm.r; roughness *= orm.g; pbr.x *= orm.b;
    }
    return makeLightingMaterial(sampleBaseColor(material,triangle,bary),pbr.x,roughness,pbr.z,pbr.y,pbr.w);
}
vec3 hitEmissive(int material, int triangle, vec2 bary)
{
    vec3 emission = materials[material*8+3].rgb;
    float layer = materials[material*8+5].z;
    return layer < 0.0 ? emission : emission * textureLod(uMaterialAtlas,vec3(hitUV(material,triangle,bary),layer),0.0).rgb;
}

float frameHash(vec2 x, int frame) {
    x += vec2(float(frame)*17.17, float(frame)*43.31);
    return fract(sin(dot(x,vec2(127.1,311.7)))*43758.5453);
}
float h(vec2 x) { return frameHash(x, uFrameIndex); }
void basis(vec3 n,out vec3 t,out vec3 b){vec3 u=abs(n.y)<.99?vec3(0,1,0):vec3(1,0,0);t=normalize(cross(u,n));b=cross(n,t);}vec3 hemi(vec3 n,float a,float b){float r=sqrt(a),p=6.2831853*b;vec3 t,bt;basis(n,t,bt);return normalize(t*r*cos(p)+bt*r*sin(p)+n*sqrt(max(0.,1.-a)));}

vec3 shadowT(vec3 ro, vec3 rd, float ep, float dst, uint oo, uint om);

vec3 hitLighting(vec3 position, vec3 normal, vec3 view, LightingMaterial surface, vec3 emissive,
                 int instance, int triangle, float epsilon, bool giRay,
                 out float opaqueShare, out bool reusedGI)
{
    // The filtered buffer already includes the hit surface's diffuse response.
    // Remove the display strength so it is applied once, not once per bounce.
    ivec2 pixel;
    reusedGI = giRay && uHasPrevGI != 0 && uGIStrength > 0.0 && dot(normal, view) > 0.0 &&
               previousPixel(position, normal, uvec2(iid(instance).x, mid(instance, triangle)), pixel);
    vec3 radiance;
    if (reusedGI) {
        vec4 indirect = texelFetch(uPrevGI, pixel, 0);
        reusedGI = finiteRaySample(indirect) && indirect.a > 0.0;
        if (reusedGI) radiance = emissive + clamp(indirect.rgb / uGIStrength, 0.0, 60000.0);
    }
    if (!reusedGI) {
#if SHADING_PBR
        vec3 ambient;
        if (uHasIBL != 0) {
            ambient = uEnvironmentTint * (iblDiffuse(surface, normal) + iblSpecular(surface, normal, view));
        } else {
            ambient = surface.ka * sky(normal) + sky(reflect(-view, normal)) *
                unfilteredSkySpecularWeight(surface, dot(normal, view));
        }
        radiance = emissive + ambient * uAmbientStrength;
#else
        radiance = emissive + surface.ka * sky(normal) * (0.5 * uAmbientStrength);
#endif
    }
    for (int i = 0; i < min(uPointLightCount, MAX_LIGHTS); ++i) {
        vec3 diffuse, specular;
        evaluatePointLight(position, normal, view, surface,
                           uLightPositions[i], uLightSources[i], uLightRadii[i].x, true, diffuse, specular);
        radiance += diffuse + specular;
    }
    for (int i = uPointLightCount; i < min(uLightCount, MAX_LIGHTS); ++i) {
        vec3 diffuse, specular;
        evaluateDirectionalLight(normal, view, surface,
                                 uLightPositions[i], uLightSources[i], true, diffuse, specular);
        vec3 visibility = vec3(1.0);
        if (i == uSunShadowIndex && dot(normal, uLightPositions[i]) > 0.0) {
            // Offset from the triangle plane even on normal-mapped surfaces.
            vec3 face = cross(tp(triangle,1) - tp(triangle,0), tp(triangle,2) - tp(triangle,0));
            vec3 geometric = xn(ir0(instance), ir1(instance), ir2(instance), face);
            if (dot(geometric, normal) < 0.0) geometric = -geometric;
            visibility = shadowT(position + epsilon * geometric, uLightPositions[i], epsilon, 1e20,
                                 iid(instance).x, mid(instance, triangle));
        }
        radiance += (diffuse + specular) * visibility;
    }
    // Stop at the second interface. Approximate the transmitted background
    // by one reference distance of tinted sky, never another scene trace.
    opaqueShare = 1.0;
    if (uDoTranslucency != 0) {
        uint identity = mid(instance, triangle);
        vec4 optics = po(identity, 1);
        if (optics.z > 0.5) {
            vec4 tint = po(identity, 0);
            opaqueShare = clamp(tint.a, 0.0, 1.0);
            if (opaqueShare < 1.0) {
                vec3 N = dot(view, normal) > 0.0 ? normal : -normal;
                vec3 F = F_Schlick(vec3(glassF0(optics.x)), clamp(dot(view, N), 0.0, 1.0));
                vec3 transmitted = tint.rgb * sky(refract(-view, N, 1.0 / max(optics.x, 1.0)));
                vec3 glass = mix(transmitted, sky(reflect(-view, N)), F);
                return mix(emissive + glass, radiance, opaqueShare);
            }
        }
    }
    return radiance;
}

vec3 shadeRay(vec3 origin, vec3 direction, float epsilon, uint originObject, uint originMaterial)
{
    float distance;
    int instance, triangle;
    vec2 bary;
    if (!trace(origin, direction, epsilon, 1e20, originObject, originMaterial, distance, instance, triangle, bary, false))
        return sky(direction);
    int material = mi(instance, triangle);
    float opaqueShare;
    bool unused;
    return hitLighting(origin + direction * distance, hitNormal(instance, triangle, bary),
                       normalize(-direction), hitMaterial(material, triangle, bary),
                       hitEmissive(material, triangle, bary), instance, triangle, epsilon, false, opaqueShare, unused);
}

vec3 beer(vec3 color, float referenceDistance, float distance)
{
    vec3 sigma = -log(clamp(color, vec3(.0001), vec3(1))) / max(referenceDistance, .0001);
    return exp(-sigma * max(distance, 0.0));
}

int findIns(uint id)
{
    for (int i = 0; i < uInstanceCount; ++i) if (iid(i).x == id) return i;
    return -1;
}

// GGX visible normals by spherical-cap sampling in stretched view space.
// The VNDF includes incident G1. Do not resample masked outgoing directions
// (that would renormalize the PDF). They have zero weight below the horizon.
vec3 glassFacet(vec3 I, vec3 N, float roughness, vec2 seed, out float alpha)
{
    alpha = 0.0;
    if (roughness <= BRDF_MIN_ROUGHNESS) return N;
    vec3 t, b;
    basis(N, t, b);
    mat3 frame = mat3(t, b, N);
    vec3 stretch = vec3(roughness, roughness, 1.0);
    vec3 V = normalize(stretch * (transpose(frame) * -I));
    for (int i = 0; i < 4; ++i) {
        float phi = 2.0 * BRDF_PI * frameHash(seed, uOpticsFrameIndex);
        float z = 1.0 - (1.0 + V.z) * frameHash(seed.yx + vec2(13.1, 29.7), uOpticsFrameIndex);
        vec3 cap = vec3(sqrt(max(1.0 - z*z, 0.0)) * vec2(cos(phi), sin(phi)), z);
        vec3 m = frame * (stretch * (V + cap));
        if (dot(m, m) > 1e-12 && dot(I, m) < 0.0 && dot(m, N) > 0.0) {
            alpha = roughness;
            return normalize(m);
        }
        seed += vec2(5.37, 11.91);
    }
    // Four degenerate samples: use the macro normal and unit weight for
    // this event only. Later interfaces and frames still sample roughness.
    return N;
}

// Separable Smith G / incident G1 leaves the outgoing GGX G1.
float glassWeight(float cosine, float alpha)
{
    if (alpha == 0.0) return 1.0;
    if (cosine <= 0.0) return 0.0;
    float c2 = cosine * cosine;
    return 2.0 * cosine / (cosine + sqrt(c2 + alpha * alpha * (1.0 - c2)));
}

vec3 glassRay(vec3 p, vec3 I, vec3 N, float ep, uvec2 ids, vec4 p0, vec4 p1,
              vec3 origin, PbrMaterial surface, vec2 fc)
{
    float alpha;
    vec3 m = glassFacet(I, N, surface.roughness, fc + vec2(3.73, 17.53), alpha);
    vec3 R = normalize(reflect(I, m));
    float weight = glassWeight(dot(R, N), alpha);
    vec3 reflected = weight > 0.0 ? weight * shadeRay(origin, R, ep, ids.x, ids.y) : vec3(0.0);
    float F = F_Schlick(surface.f0, clamp(dot(-I, m), 0.0, 1.0)).x;
    float eta = max(p1.x, 1.0);
    vec3 insideDirection = refract(I, m, 1.0 / eta);
    // Entry must travel into the shell, opposite the outward macro normal.
    if (dot(insideDirection, insideDirection) < 1e-8 || dot(insideDirection, N) >= 0.0) return reflected;
    int ins = findIns(ids.x);
    if (ins < 0 || !iclosed(ins)) return reflected;
    insideDirection = normalize(insideDirection);
    float transmission = glassWeight(-dot(insideDirection, N), alpha);
    vec3 insideOrigin = p - N * ep;
    float insideDistance = 0.0;
    for (int bounce = 0; bounce < 4; ++bounce) {
        float xt = 1e20;
        int tr;
        vec2 ba;
        if (!blas(ins, insideOrigin, insideDirection, ep, 0u, 0u, xt, tr, ba) ||
            mid(ins, tr) != ids.y) return reflected;
        insideDistance += xt;
        vec3 hit = insideOrigin + insideDirection * xt;
        vec3 normal = hitNormal(ins, tr, ba);
        vec3 exitN = dot(insideDirection, normal) < 0.0 ? normal : -normal;
        vec3 exitM = glassFacet(insideDirection, exitN, surface.roughness,
                                fc + float(bounce + 1) * vec2(31.17, 73.39), alpha);
        vec3 outDir = refract(insideDirection, exitM, eta);
        if (dot(outDir, outDir) >= 1e-8 && dot(outDir, exitN) < 0.0) {
            vec3 transmitted = shadeRay(hit - exitN * ep, normalize(outDir), ep, ids.x, ids.y);
            transmission *= glassWeight(-dot(outDir, exitN), alpha);
            return F * reflected + (1.0 - F) * beer(p0.rgb, p1.y, insideDistance) * transmitted * transmission;
        }
        insideDirection = normalize(reflect(insideDirection, exitM));
        transmission *= glassWeight(dot(insideDirection, exitN), alpha);
        if (transmission <= 0.0) return F * reflected;
        insideOrigin = hit + insideDirection * ep;
    }
    return reflected;
}
vec3 shadowT(vec3 ro, vec3 rd, float ep, float dst, uint oo, uint om)
{
    vec3 throughput = vec3(1);
    bool crossed = false;
    vec3 origin = ro;
    float remain = dst;
    for (int step = 0; step < 12; ++step) {
        if (remain <= ep) return throughput;
        float ht;
        int hi, tr;
        vec2 ba;
        if (!trace(origin, rd, ep, remain-ep, oo, om, ht, hi, tr, ba, true)) return throughput;
        int m = mi(hi, tr);
        vec4 q0 = so(m, 0), q1 = so(m, 1);
        if (q1.z < .5) return vec3(0);
        if (q1.w < .5) {
            float advance = ht + ep;
            origin += rd * advance;
            remain -= advance;
            oo = 0u;
            om = 0u;
            continue;
        }
        if (crossed || !iclosed(hi)) return vec3(0);
        vec3 hp = origin + rd * ht;
        float xt = remain - ht;
        int xtr;
        vec2 xb;
        if (!blas(hi, hp + rd*ep, rd, ep, 0u, 0u, xt, xtr, xb) || mid(hi,xtr) != mid(hi,tr))
            return vec3(0);
        // Only the glass share transmits light. Unregistered optical records
        // retain the legacy shadow behavior, as for primary and secondary rays.
        if (po(mid(hi,tr), 1).z > .5) throughput *= 1.0 - clamp(q0.a, 0.0, 1.0);
        float cosine = clamp(abs(dot(-rd, hitNormal(hi,tr,ba))), 0., 1.);
        throughput *= (1. - F_Schlick(vec3(glassF0(q1.x)), cosine).x) * beer(q0.rgb, q1.y, xt);
        float advance = ht + ep + xt;
        origin += rd * advance;
        remain -= advance;
        oo = 0u;
        om = 0u;
        crossed = true;
    }
    return vec3(0);
}
vec3 lightVisibility(vec3 org, vec3 d, float ep, float dst, uvec2 ids, vec2 fc, int l)
{
    vec3 t, b;
    basis(d, t, b);
    vec3 visible = vec3(0);
    for (int s = 0; s < 16; ++s) {
        if (s >= uShadowSamples) break;
        vec2 seed = fc + vec2(float(l)*37.17+float(s)*11.73, float(l)*19.31+float(s)*7.91);
        float a = h(seed), q = h(seed.yx + vec2(13.1,29.7));
        vec3 jd = normalize(d + (t*cos(6.2831853*q) + b*sin(6.2831853*q))*uShadowSoftness*sqrt(a));
        visible += shadowT(org, jd, ep, dst, ids.x, ids.y);
    }
    return visible / float(uShadowSamples);
}

// Glass uses its own dielectric interface even in a Phong view. The optical
// output replaces local raster lighting, so surface highlights survive at zero opacity.
vec3 glassLighting(vec3 p, vec3 N, vec3 V, PbrMaterial surface, vec3 org,
                   float ep, uvec2 ids, vec2 fc)
{
    vec3 result = vec3(0.0);
    for (int i = 0; i < min(uLightCount, MAX_LIGHTS); ++i) {
        vec3 L = uLightPositions[i], incident = uLightSources[i];
        bool point = i < uPointLightCount;
        if (point)
            pointLightIncident(p, uLightPositions[i], uLightSources[i], uLightRadii[i].x, L, incident);
        if (dot(N, L) <= 0.0) continue;
        vec3 diffuse, specular;
        CookTorranceBxDF(surface, N, L, V, incident, diffuse, specular);
        vec3 visibility = vec3(1.0);
        if (uDoShadows != 0 && (point || i == uSunShadowIndex))
            visibility = lightVisibility(org, L, ep, point ? length(uLightPositions[i] - p) : 1e20, ids, fc, i);
        result += specular * visibility;
    }
    return result;
}

// Raster TES is view-dependent. Find this receiver's baked facet on the
// camera ray, without moving the start of any visibility interval.
vec3 shadowOrigin(vec3 p, vec3 gn, uvec2 ids, float ep)
{
    vec3 fallback = p + gn * ep;
    int ins = int(ids.x) - 1;
    if (ins < 0 || ins >= uInstanceCount || iid(ins).x != ids.x)
        ins = findIns(ids.x);
    if (ins < 0 || !icasters(ins)) return fallback;
    vec3 dir = uOrthographic != 0 ? -uCameraBackward : normalize(p-uEye);
    vec3 rayEye = uOrthographic != 0 ? p - dir * max(dot(p-uEye,dir),0.0) : uEye;
    float t = 1e20;
    int tr;
    vec2 bary;
    if (!blas(ins,rayEye,dir,ep,0u,0u,t,tr,bary) || mid(ins,tr) != ids.y)
        return fallback;
    mat3 model = inverse(transpose(mat3(ir0(ins).xyz,ir1(ins).xyz,ir2(ins).xyz)));
    vec3 a = model * (tp(tr,1)-tp(tr,0));
    vec3 b = model * (tp(tr,2)-tp(tr,0));
    vec3 normal = normalize(cross(a,b));
    if (dot(normal,dir)>0.) normal = -normal;
    float edge = max(length(a),length(b));
    return rayEye + dir*t + normal*clamp(.015*edge, ep, 2.*ep);
}

void main(){ivec2 px=ivec2(gl_GlobalInvocationID.xy);if(any(greaterThanEqual(px,uOutputSize)))return;vec2 uv=(vec2(px)+vec2(.5))/vec2(uOutputSize);vec2 fc=vec2(float(px.x)+.5,float(uOutputSize.y-px.y)-.5);if((uDoShadows != 0))imageStore(oShadowMask,px,vec4(0,0,0,1));if((uDoGI != 0))imageStore(oGIRadiance,px,vec4(0));if((uDoReflections != 0)||(uDoTranslucency != 0))imageStore(oOpticalContribution,px,vec4(0,0,0,1));vec4 pc=textureLod(uPositionCoverage,uv,0.0);if(pc.a<=.5)return;vec3 p=pc.xyz;vec4 shadingNormal=textureLod(uShadingNormal,uv,0.0), geometricNormal=textureLod(uGeometricNormal,uv,0.0);
vec3 sn=normalize(shadingNormal.xyz),gn=normalize(geometricNormal.xyz);
vec4 baseColorRoughness=textureLod(uBaseColorRoughness,uv,0.0);
vec2 properties = textureLod(uMaterialProperties,uv,0.0).rg;
LightingMaterial primary=makeLightingMaterial(baseColorRoughness.rgb,properties.x,
                                 baseColorRoughness.a,geometricNormal.a,shadingNormal.a,properties.y);
uvec2 ids=textureLod(uIdentity,uv,0.0).rg;
float ep=.0015+.001*length(p-uEye);
vec3 org=p+gn*ep;
vec3 shadowOrg = pc.a > 1.0 && uDoShadows != 0 ? shadowOrigin(p,gn,ids,ep) : org;
float opacity = 1.0;
vec3 glassRadiance = vec3(0.0);
if (uDoTranslucency != 0) {
    vec4 p1 = po(ids.y, 1);
    if (p1.z > 0.5) {
        vec4 p0 = po(ids.y, 0);
        opacity = clamp(p0.a, 0.0, 1.0);
        if (opacity < 1.0) {
            vec3 I = (uOrthographic != 0 ? -uCameraBackward : normalize(p - uEye));
            vec3 N = dot(I, sn) < 0.0 ? sn : -sn;
            PbrMaterial glass = PbrMaterial(vec3(0), vec3(glassF0(p1.x)), vec3(0),
                                            baseColorRoughness.a, shadingNormal.a);
            glassRadiance = glassLighting(p, N, -I, glass, shadowOrg, ep, ids, fc)
                          + glassRay(p, I, N, ep, ids, p0, p1, org, glass, fc);
            if (opacity == 0.0) {
                imageStore(oOpticalContribution, px, vec4(glassRadiance, 0.0));
                return;
            }
        }
    }
}
if (uDoShadows != 0) {
    vec3 unshadowed = vec3(0), shadowed = vec3(0), v = (uOrthographic != 0 ? uCameraBackward : normalize(uEye - p));
    // Keep point arithmetic in its own loop. Merging the point and sun
    // branches changes rounding in the legacy ray visibility references.
    for (int l = 0; l < MAX_LIGHTS; ++l) {
        if (l >= uPointLightCount) break;
        vec3 to = uLightPositions[l] - p;
        float dst = length(to);
        if (dst <= 1e-5) continue;
        vec3 df, ss;
        evaluatePointLight(p, sn, v, primary, uLightPositions[l], uLightSources[l], uLightRadii[l].x, true, df, ss);
        vec3 contribution = df + ss;
        unshadowed += contribution;
        vec3 d = to / dst;
        shadowed += contribution * lightVisibility(shadowOrg, d, ep, dst, ids, fc, l);
    }
    for (int l = uPointLightCount; l < min(uLightCount, MAX_LIGHTS); ++l) {
        vec3 d = uLightPositions[l], df, ss;
        evaluateDirectionalLight(sn, v, primary, d, uLightSources[l], true, df, ss);
        vec3 contribution = df + ss;
        unshadowed += contribution;
        if (l != uSunShadowIndex) {
            shadowed += contribution;
            continue;
        }
        // Use the same unbounded interval as secondary scene rays.
        shadowed += contribution * lightVisibility(shadowOrg, d, ep, 1e20, ids, fc, l);
    }
    vec3 ratio = vec3(1);
    if (unshadowed.r != 0.) ratio.r = shadowed.r / max(unshadowed.r, 1e-5);
    if (unshadowed.g != 0.) ratio.g = shadowed.g / max(unshadowed.g, 1e-5);
    if (unshadowed.b != 0.) ratio.b = shadowed.b / max(unshadowed.b, 1e-5);
    // The spare alpha flags deterministic relief edges for RayFilter.
    bool hardRelief = pc.a > 1. && uShadowSoftness == 0.;
    imageStore(oShadowMask, px, vec4(clamp(ratio, vec3(0), vec3(1)), hardRelief ? -1. : 1.));
}
// Each GI bounce receives indirect diffuse with its own AO in PBR mode.
#if SHADING_PBR
vec3 throughput = primary.ka;
#else
vec3 throughput = primary.kd;
#endif
if((uDoGI != 0)&&uGISamples>0){vec3 g=vec3(0);for(int s=0;s<32;++s){if(s>=uGISamples)break;vec3 ro=org,rd=hemi(gn,h(fc+vec2(float(s)*1.7,.13)),h(fc.yx+vec2(float(s)*2.3,.71))),through=throughput;uint oo=ids.x,om=ids.y;if(uGIBounces==0){float ht;int hi,tr;vec2 ba;if(!trace(ro,rd,ep,1e20,oo,om,ht,hi,tr,ba,false))g+=through*sky(rd);continue;}for(int bn=0;bn<4;++bn){if(bn>=uGIBounces)break;float ht;int hi,tr;vec2 ba;if(!trace(ro,rd,ep,1e20,oo,om,ht,hi,tr,ba,false)){g+=through*sky(rd);break;}int material=mi(hi,tr);vec3 n=hitNormal(hi,tr,ba);LightingMaterial surface=hitMaterial(material,tr,ba);
if (!validRayNormal(n)) break;
vec3 hp = ro + rd * ht;
float opaqueShare;
bool reusedGI;
g += through * hitLighting(hp, n, normalize(-rd), surface, hitEmissive(material,tr,ba), hi, tr, ep,
                           true, opaqueShare, reusedGI);
// A valid history estimates the entire remaining path. Continue the explicit
// trace only on misses, up to the authored ray budget (zero still means AO).
if (reusedGI) break;
through *= opaqueShare;
#if SHADING_PBR
through *= surface.ka;
#else
through *= surface.kd;
#endif
ro=hp+n*ep;rd=hemi(n,h(fc+vec2(float(s*11+bn),.37)),h(fc.yx+vec2(float(s*13),float(bn)+.61)));oo=iid(hi).x;om=mid(hi,tr);}}imageStore(oGIRadiance,px,storeGI(g*(uGIStrength/float(uGISamples))));}
if ((uDoReflections != 0) || (uDoTranslucency != 0)) {
    vec3 I = (uOrthographic != 0 ? -uCameraBackward : normalize(p - uEye)), rd = normalize(reflect(I, sn));
#if SHADING_PBR
    // Raster retains the complementary IBL share. Weight the traced hit or miss once.
    float reflectionBlend = pbrReflectionBlend(primary, uDoReflections != 0 ? uReflectionStrength : 0.0);
    vec3 kr = reflectionBlend * pbrMirrorWeight(primary, dot(sn, -I));
    float kl = 1.0;
    bool traceReflection = any(greaterThan(kr, vec3(0.0)));
#else
    float mir = max(primary.km.r, max(primary.km.g, primary.km.b));
    float kr = uDoReflections != 0 ? clamp(mir * uReflectionStrength, 0.0, 1.0) : 0.0;
    float kl = 1.0 - kr;
    bool traceReflection = kr > 0.0;
#endif
    vec3 reflected = traceReflection ? shadeRay(org, rd, ep, ids.x, ids.y) : vec3(0.0);
    // Destination factor kl retains opaque raster lighting (including IBL
    // and GI). Mix the two complete surfaces once, including their reflections.
    vec4 optical = vec4(kr * reflected, kl);
    if (opacity < 1.0) optical = mix(vec4(glassRadiance, 0.0), optical, opacity);
    imageStore(oOpticalContribution, px, optical);
}
}
