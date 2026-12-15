#pragma once

namespace HardwareRasterShaders
{
inline constexpr const char* Vertex = R"GLSL(#version 330 core
invariant gl_Position;
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
#ifdef TESSELLATED
layout(location = 2) in vec4 aUV;
layout(location = 7) in vec4 aDisplacementNormal;
layout(location = 8) in vec4 aEdgeUV;
#else
layout(location = 2) in vec2 aUV;
layout(location = 7) in mat3 aNormalTransform;
#endif
layout(location = 3) in mat4 aModel;
layout(location = 10) in uvec2 aIdentities;
layout(location = 11) in vec4 aAlbedoShininess;
layout(location = 12) in vec4 aAmbientMirror;
layout(location = 13) in vec4 aSpecularTilingX;
layout(location = 14) in vec4 aEmissiveTilingY;
uniform mat4 uViewProjection;
out VS_OUT {
#ifdef TESSELLATED
    invariant vec3 worldPosition;
#else
    vec3 worldPosition;
#endif
    vec3 shadingNormal;
#ifdef TESSELLATED
    invariant vec2 uv;
#else
    vec2 uv;
#endif
    flat uvec2 identities; flat vec4 albedoShininess; flat vec4 ambientMirror; flat vec4 specularTilingX; flat vec4 emissiveTilingY;
#ifdef TESSELLATED
    invariant vec4 displacementNormal;
    invariant vec2 displacementUV;
    invariant vec4 edgeUV;
#endif
} vsOut;
void main()
{
#ifdef TESSELLATED
    mat3 aNormalTransform = transpose(inverse(mat3(aModel)));
    vsOut.displacementNormal = vec4(aNormalTransform * aDisplacementNormal.xyz, aDisplacementNormal.w);
    vsOut.edgeUV = aEdgeUV;
    vsOut.displacementUV = aUV.zw;
#endif
    vec4 world = aModel * vec4(aPosition, 1.0);
    vsOut.worldPosition = world.xyz;
    vec3 worldNormal = aNormalTransform * aNormal;
#ifdef FORWARD_SHADING
    vsOut.shadingNormal = worldNormal;
#else
    vsOut.shadingNormal = normalize(worldNormal);
#endif
    vsOut.uv = aUV.xy;
    vsOut.identities = aIdentities;
    vsOut.albedoShininess = aAlbedoShininess;
    vsOut.ambientMirror = aAmbientMirror;
    vsOut.specularTilingX = aSpecularTilingX;
    vsOut.emissiveTilingY = aEmissiveTilingY;
    gl_Position = uViewProjection * world;
}
)GLSL";

inline constexpr const char* GeometryBeforePointLight = R"GLSL(#version 330 core
invariant gl_Position;
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
in VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec2 uv; flat uvec2 identities; flat vec4 albedoShininess; flat vec4 ambientMirror; flat vec4 specularTilingX; flat vec4 emissiveTilingY; } gsIn[];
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
#ifdef FORWARD_SHADING
const int MAX_POINT_LIGHTS = 16;
uniform int uPointLightCount;
uniform vec3 uPointLightPositions[MAX_POINT_LIGHTS];
uniform vec3 uPointLightSources[MAX_POINT_LIGHTS];
uniform vec3 uPointLightRadii[MAX_POINT_LIGHTS];
uniform vec3 uEye;
uniform vec3 uCameraBackward;
uniform int uOrthographic;
)GLSL";

inline constexpr const char* GeometryAfterPointLight = R"GLSL(
void directAt(vec3 position, vec3 normal, vec3 geometric, out vec3 diffuseIrradiance,
              out vec3 specularRadiance)
{
    vec3 N = normalize(normal);
    vec3 V = uOrthographic != 0 ? uCameraBackward : normalize(uEye - position);
#ifdef TESSELLATED
    vec3 shadowNormal = geometric;
#else
    vec3 shadowNormal = N;
#endif
    diffuseIrradiance = vec3(0.0);
    specularRadiance = vec3(0.0);
    for (int i = 0; i < uPointLightCount; ++i)
    {
        vec3 diffuse;
        vec3 specular;
        evaluatePointLight(position, N, V, vec3(1.0), gsIn[0].specularTilingX.rgb, gsIn[0].albedoShininess.a,
                           uPointLightPositions[i], uPointLightSources[i], uPointLightRadii[i].x,
                           diffuse, specular);
        diffuseIrradiance += diffuse;
        specularRadiance += specular;
    }
}
#endif
void main()
{
    vec3 edge0 = gsIn[1].worldPosition - gsIn[0].worldPosition;
    vec3 edge1 = gsIn[2].worldPosition - gsIn[0].worldPosition;
    vec3 geometric = normalize(cross(edge0, edge1));
    vec3 reference = gsIn[0].shadingNormal + gsIn[1].shadingNormal + gsIn[2].shadingNormal;
    if (dot(geometric, reference) < 0.0) geometric = -geometric;
#ifdef FORWARD_SHADING
    vec3 faceCenter = (gsIn[0].worldPosition + gsIn[1].worldPosition +
                       gsIn[2].worldPosition) / 3.0;
    vec3 faceDiffuseIrradiance;
    vec3 faceSpecular;
    directAt(faceCenter, geometric, geometric, faceDiffuseIrradiance, faceSpecular);
#endif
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
#ifdef FORWARD_SHADING
        directAt(gsIn[vertex].worldPosition,
            normalize(gsIn[vertex].shadingNormal), geometric,
            gsOut.vertexDiffuseIrradiance, gsOut.vertexSpecular);
        gsOut.faceDiffuseIrradiance = faceDiffuseIrradiance;
        gsOut.faceSpecular = faceSpecular;
#endif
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
layout(location = 2) out vec4 oShadingNormal;
layout(location = 3) out vec4 oBaseColorRoughness;
layout(location = 4) out vec4 oMaterialProperties;
layout(location = 5) out uvec2 oIdentity;
layout(location = 6) out vec4 oPrecomputedLighting;
layout(location = 7) out vec4 oEmissive;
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
    // Covered samples use alpha > 0.5. Tag patch receivers for geometry bias.
#ifdef TESSELLATED
    oPositionCoverage = vec4(fsIn.worldPosition, 2.0);
#else
    oPositionCoverage = vec4(fsIn.worldPosition, 1.0);
#endif
    oGeometricNormal = vec4(geometric, fsIn.ambientMirror.r);
    oShadingNormal = vec4(shading, fsIn.ambientMirror.g);
    oBaseColorRoughness = vec4(albedo, fsIn.albedoShininess.a);
    oMaterialProperties = vec4(fsIn.specularTilingX.rgb, fsIn.ambientMirror.a);
    oIdentity = fsIn.identities;
    oPrecomputedLighting = vec4(0.0);
    oEmissive = vec4(fsIn.emissiveTilingY.rgb, fsIn.ambientMirror.b);
}
)GLSL";
}
