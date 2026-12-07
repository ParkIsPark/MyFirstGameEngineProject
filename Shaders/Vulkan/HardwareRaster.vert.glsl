#version 450
invariant gl_Position;
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in mat4 aModel;
layout(location = 7) in mat3 aNormalTransform;
layout(location = 10) in uvec2 aIdentities;
layout(location = 11) in vec4 aAlbedoShininess;
layout(location = 12) in vec4 aAmbientMirror;
layout(location = 13) in vec4 aSpecularTilingX;
layout(location = 14) in vec4 aEmissiveTilingY;
layout(std140) uniform VSParams { mat4 uViewProjection; int uShadingModel; };
layout(location = 0) out VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec2 uv; flat uvec2 identities; flat vec4 albedoShininess; flat vec4 ambientMirror; flat vec4 specularTilingX; flat vec4 emissiveTilingY; } vsOut;
void main()
{
    vec4 world = aModel * vec4(aPosition, 1.0);
    vsOut.worldPosition = world.xyz;
    vec3 worldNormal = aNormalTransform * aNormal;
    vsOut.shadingNormal = uShadingModel == 2 ? normalize(worldNormal) : worldNormal;
    vsOut.uv = aUV;
    vsOut.identities = aIdentities;
    vsOut.albedoShininess = aAlbedoShininess;
    vsOut.ambientMirror = aAmbientMirror;
    vsOut.specularTilingX = aSpecularTilingX;
    vsOut.emissiveTilingY = aEmissiveTilingY;
    gl_Position = uViewProjection * world;
}
