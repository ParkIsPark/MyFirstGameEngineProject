#version 450
#ifdef TESSELLATED
uniform sampler2D uDisplacementTexture;
#endif
layout(std140) uniform FSParams {
    int uShadingModel;
    int uHasDiffuseTexture;
    int uRepeatDiffuseTexture;
    int uHasSky;
    int uHasEmissiveTexture;
    vec3 uEnvironmentTint;
    vec3 uSkyHorizon;
    vec3 uSkyZenith;
    float uSkyExponent;
    float uAmbientStrength;
};
layout(location = 0) in GS_OUT {
    vec3 shadingNormal;
    vec2 uv;
    flat vec3 geometricNormal;
    vec3 vertexDiffuseIrradiance;
    vec3 vertexSpecular;
    flat vec3 faceDiffuseIrradiance;
    flat vec3 faceSpecular;
    flat vec3 kd;
    flat vec3 ka;
    vec3 kdDelta;
    vec3 kaDelta;
    flat vec3 faceKdDelta;
    flat vec3 faceKaDelta;
    flat vec3 emissive;
    flat vec2 tiling;
} fsIn;
layout(location=0) out vec4 oHDR;

uniform sampler2D uDiffuseTexture;
uniform sampler2D uEmissiveTexture;
uniform sampler2D uSky;

vec3 forwardSky(vec3 direction) {
 if ((uHasSky == 0)) { float k=pow(clamp(direction.y*0.5+0.5,0.0,1.0),max(uSkyExponent,0.01)); return mix(uSkyHorizon,uSkyZenith,k); }
 vec3 d=normalize(direction); float u=atan(d.z,d.x)*0.1591549431+0.5; float v=asin(clamp(d.y,-1.0,1.0))*0.3183098862+0.5;
 return texture(uSky,vec2(u,v)).rgb;
}

void main() {
 vec3 baseColorTexel=vec3(1.0);
 if (uHasDiffuseTexture != 0) { vec2 tiled=fsIn.uv*fsIn.tiling; vec2 addressed=(uRepeatDiffuseTexture != 0) ? fract(tiled) : clamp(tiled,0.0,1.0); baseColorTexel=texture(uDiffuseTexture,addressed).rgb; }
 vec3 geometric=normalize(fsIn.geometricNormal);
 vec3 shading=normalize(fsIn.shadingNormal);
 if (uShadingModel==0) shading=geometric;
 vec3 diffuseIrradiance=uShadingModel==0 ? fsIn.faceDiffuseIrradiance : fsIn.vertexDiffuseIrradiance;
 vec3 specularRadiance=uShadingModel==0 ? fsIn.faceSpecular : fsIn.vertexSpecular;
 vec3 kd=fsIn.kd+(uShadingModel==0 ? fsIn.faceKdDelta : fsIn.kdDelta);
 vec3 ka=fsIn.ka+(uShadingModel==0 ? fsIn.faceKaDelta : fsIn.kaDelta);
 vec3 direct=(kd*baseColorTexel)*diffuseIrradiance+specularRadiance;
 vec3 ambient=(ka*baseColorTexel)*forwardSky(normalize(shading))*uEnvironmentTint*(0.5*uAmbientStrength);
 vec3 emissive=fsIn.emissive;
 if (uHasEmissiveTexture != 0) { vec2 tiled=fsIn.uv*fsIn.tiling; vec2 addressed=uRepeatDiffuseTexture != 0 ? fract(tiled) : clamp(tiled,0.0,1.0); emissive *= texture(uEmissiveTexture,addressed).rgb; }
 oHDR=vec4(emissive+(ambient+direct+vec3(0.0)),1.0);
}
