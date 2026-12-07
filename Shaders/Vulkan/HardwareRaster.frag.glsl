#version 450
layout(location = 0) in GS_OUT {
    vec3 worldPosition;
    vec3 shadingNormal;
    vec2 uv;
    flat vec3 geometricNormal;
    vec3 vertexDiffuseIrradiance;
    vec3 vertexSpecular;
    flat vec3 faceDiffuseIrradiance;
    flat vec3 faceSpecular;
    flat uvec2 identities;
    flat vec4 albedoShininess;
    flat vec4 ambientMirror;
    flat vec4 specularTilingX;
    flat vec4 emissiveTilingY;
} fsIn;
layout(location = 0) out vec4 oPositionCoverage;
layout(location = 1) out vec4 oGeometricNormal;
layout(location = 2) out vec4 oShadingNormalModel;
layout(location = 3) out vec4 oAlbedoShininess;
layout(location = 4) out vec4 oSpecularMirror;
layout(location = 5) out uvec2 oIdentity;
layout(location = 6) out vec4 oPrecomputedLighting;
layout(location = 7) out vec4 oEmissive;
layout(std140) uniform FSParams { int uShadingModel; int uHasDiffuseTexture; int uRepeatDiffuseTexture; } fsParams;
uniform sampler2D uDiffuseTexture;
void main()
{
    vec3 albedo = fsIn.albedoShininess.rgb;
    if (fsParams.uHasDiffuseTexture != 0)
    {
        vec2 tiled = fsIn.uv * vec2(fsIn.specularTilingX.a, fsIn.emissiveTilingY.a);
        vec2 addressed = fsParams.uRepeatDiffuseTexture != 0 ? fract(tiled) : clamp(tiled, 0.0, 1.0);
        albedo *= texture(uDiffuseTexture, addressed).rgb;
    }
    vec3 geometric = normalize(fsIn.geometricNormal);
    vec3 shading = normalize(fsIn.shadingNormal);
    if (fsParams.uShadingModel == 0) shading = geometric;
    oPositionCoverage = vec4(fsIn.worldPosition, 1.0);
    oGeometricNormal = vec4(geometric, fsIn.ambientMirror.r);
    oShadingNormalModel = vec4(shading, float(fsParams.uShadingModel));
    oAlbedoShininess = vec4(albedo, fsIn.albedoShininess.a);
    oSpecularMirror = vec4(fsIn.specularTilingX.rgb, fsIn.ambientMirror.a);
    oIdentity = fsIn.identities;
    vec3 diffuseIrradiance = fsParams.uShadingModel == 0
        ? fsIn.faceDiffuseIrradiance : fsIn.vertexDiffuseIrradiance;
    vec3 specularRadiance = fsParams.uShadingModel == 0
        ? fsIn.faceSpecular : fsIn.vertexSpecular;
    vec3 precomputed = albedo * diffuseIrradiance + specularRadiance;
    oPrecomputedLighting = vec4(precomputed, fsIn.ambientMirror.g);
    oEmissive = vec4(fsIn.emissiveTilingY.rgb, fsIn.ambientMirror.b);
}
