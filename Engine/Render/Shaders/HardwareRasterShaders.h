#pragma once

namespace HardwareRasterShaders
{
inline constexpr const char* Vertex = R"GLSL(#version 330 core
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
uniform mat4 uView;
uniform mat4 uProjection;
uniform int uShadingModel;
out VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec2 uv; flat uvec2 identities; flat vec4 albedoShininess; flat vec4 ambientMirror; flat vec4 specularTilingX; flat vec4 emissiveTilingY; } vsOut;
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
    vec4 clip = -uProjection * uView * world;
    clip.z = -clip.z;
    gl_Position = clip;
}
)GLSL";

inline constexpr const char* GeometryBeforePointLight = R"GLSL(#version 330 core
invariant gl_Position;
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
in VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec2 uv; flat uvec2 identities; flat vec4 albedoShininess; flat vec4 ambientMirror; flat vec4 specularTilingX; flat vec4 emissiveTilingY; } gsIn[];
const int MAX_POINT_LIGHTS = 16;
uniform int uPointLightCount;
uniform vec3 uPointLightPositions[MAX_POINT_LIGHTS];
uniform vec3 uPointLightSources[MAX_POINT_LIGHTS];
uniform vec3 uEye;
out GS_OUT {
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
} gsOut;
)GLSL";

inline constexpr const char* GeometryAfterPointLight = R"GLSL(
void directAt(vec3 position, vec3 normal, out vec3 diffuseIrradiance,
              out vec3 specularRadiance)
{
    vec3 N = normalize(normal);
    vec3 V = normalize(uEye - position);
    diffuseIrradiance = vec3(0.0);
    specularRadiance = vec3(0.0);
    for (int i = 0; i < uPointLightCount; ++i)
    {
        vec3 diffuse;
        vec3 specular;
        evaluatePointLight(position, N, V, vec3(1.0), gsIn[0].specularTilingX.rgb, gsIn[0].albedoShininess.a,
                           uPointLightPositions[i], uPointLightSources[i],
                           diffuse, specular);
        diffuseIrradiance += diffuse;
        specularRadiance += specular;
    }
}
void main()
{
    vec3 edge0 = gsIn[1].worldPosition - gsIn[0].worldPosition;
    vec3 edge1 = gsIn[2].worldPosition - gsIn[0].worldPosition;
    vec3 geometric = normalize(cross(edge0, edge1));
    vec3 reference = gsIn[0].shadingNormal + gsIn[1].shadingNormal + gsIn[2].shadingNormal;
    if (dot(geometric, reference) < 0.0) geometric = -geometric;
    vec3 faceCenter = (gsIn[0].worldPosition + gsIn[1].worldPosition +
                       gsIn[2].worldPosition) / 3.0;
    vec3 faceDiffuseIrradiance;
    vec3 faceSpecular;
    directAt(faceCenter, geometric, faceDiffuseIrradiance, faceSpecular);
    for (int vertex = 0; vertex < 3; ++vertex)
    {
        gl_Position = gl_in[vertex].gl_Position;
        gsOut.worldPosition = gsIn[vertex].worldPosition;
        gsOut.shadingNormal = gsIn[vertex].shadingNormal;
        gsOut.uv = gsIn[vertex].uv;
        gsOut.identities = gsIn[vertex].identities;
        gsOut.albedoShininess = gsIn[vertex].albedoShininess;
        gsOut.ambientMirror = gsIn[vertex].ambientMirror;
        gsOut.specularTilingX = gsIn[vertex].specularTilingX;
        gsOut.emissiveTilingY = gsIn[vertex].emissiveTilingY;
        gsOut.geometricNormal = geometric;
        directAt(gsIn[vertex].worldPosition,
            normalize(gsIn[vertex].shadingNormal),
            gsOut.vertexDiffuseIrradiance, gsOut.vertexSpecular);
        gsOut.faceDiffuseIrradiance = faceDiffuseIrradiance;
        gsOut.faceSpecular = faceSpecular;
        EmitVertex();
    }
    EndPrimitive();
}
)GLSL";

inline constexpr const char* Fragment = R"GLSL(#version 330 core
in GS_OUT {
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
uniform int uShadingModel;
uniform bool uHasDiffuseTexture;
uniform bool uRepeatDiffuseTexture;
uniform sampler2D uDiffuseTexture;
void main()
{
    vec3 albedo = fsIn.albedoShininess.rgb;
    if (uHasDiffuseTexture)
    {
        vec2 tiled = fsIn.uv * vec2(fsIn.specularTilingX.a, fsIn.emissiveTilingY.a);
        vec2 addressed = uRepeatDiffuseTexture ? fract(tiled) : clamp(tiled, 0.0, 1.0);
        albedo *= texture(uDiffuseTexture, addressed).rgb;
    }
    vec3 geometric = normalize(fsIn.geometricNormal);
    vec3 shading = normalize(fsIn.shadingNormal);
    if (uShadingModel == 0) shading = geometric;
    oPositionCoverage = vec4(fsIn.worldPosition, 1.0);
    oGeometricNormal = vec4(geometric, fsIn.ambientMirror.r);
    oShadingNormalModel = vec4(shading, float(uShadingModel));
    oAlbedoShininess = vec4(albedo, fsIn.albedoShininess.a);
    oSpecularMirror = vec4(fsIn.specularTilingX.rgb, fsIn.ambientMirror.a);
    oIdentity = fsIn.identities;
    vec3 diffuseIrradiance = uShadingModel == 0
        ? fsIn.faceDiffuseIrradiance : fsIn.vertexDiffuseIrradiance;
    vec3 specularRadiance = uShadingModel == 0
        ? fsIn.faceSpecular : fsIn.vertexSpecular;
    vec3 precomputed = albedo * diffuseIrradiance + specularRadiance;
    oPrecomputedLighting = vec4(precomputed, fsIn.ambientMirror.g);
    oEmissive = vec4(fsIn.emissiveTilingY.rgb, fsIn.ambientMirror.b);
}
)GLSL";
}
