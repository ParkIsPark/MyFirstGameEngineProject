#version 450
#extension GL_GOOGLE_include_directive : require
#include "ShadingModels.glsl"
invariant gl_Position;
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) in VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec2 uv; flat uvec2 identities; flat vec4 baseColorRoughness; flat vec4 metallicMicroOcclusionAOOpacity; flat vec4 emissiveTilingX; flat vec4 tilingY; } gsIn[];
const int MAX_POINT_LIGHTS = 16;
layout(std140) uniform GSParams { int uPointLightCount; vec3 uPointLightPositions[MAX_POINT_LIGHTS]; vec3 uPointLightSources[MAX_POINT_LIGHTS]; vec3 uEye; } gsParams;
layout(location = 0) out GS_OUT {
    vec3 shadingNormal;
    vec2 uv;
    flat vec3 geometricNormal;
    vec3 vertexDiffuseIrradiance;
    vec3 vertexSpecular;
    flat vec3 faceDiffuseIrradiance;
    flat vec3 faceSpecular;
    flat vec3 kd;
    flat vec3 ka;
    flat vec3 emissive;
    flat vec2 tiling;
} gsOut;

uniform samplerCube uShadowCube;
layout(std140) uniform GSShadow { vec3 uShadowLightPosition; float uShadowNear, uShadowFar, uShadowTexel; int uShadowLightIndex; };
float pointShadow(vec3 position, vec3 normal) {
    vec3 d=position-uShadowLightPosition;
    float distanceToLight=length(d);
    if (distanceToLight<=uShadowNear) return 1.0;
    vec3 N=normalize(normal);
    float NdotL=clamp(dot(N,-d/distanceToLight),0.0,1.0);
    float normalOffset=distanceToLight*uShadowTexel*sqrt(max(1.0-NdotL*NdotL,0.0));
    d+=N*normalOffset;
    float major=max(max(abs(d.x),abs(d.y)),abs(d.z));
    if (major<=uShadowNear || major>=uShadowFar) return 1.0;
    float expected=uShadowFar/(uShadowFar-uShadowNear)-uShadowFar*uShadowNear/((uShadowFar-uShadowNear)*major);
    float slope=1.0-NdotL;
    float bias=0.00015+min(0.0015*slope,0.00075);
    vec3 direction=normalize(d);
    vec3 tangent=normalize(cross(direction,abs(direction.y)<0.99 ? vec3(0,1,0) : vec3(1,0,0)));
    vec3 bitangent=cross(direction,tangent);
    vec3 offsets[5]=vec3[5](vec3(0),tangent,-tangent,bitangent,-bitangent);
    float visible=0.0;
    for(int k=0;k<5;++k) visible += expected-bias<=texture(uShadowCube,direction+offsets[k]*uShadowTexel).r ? 1.0 : 0.0;
    return visible/5.0;
}

void directAt(vec3 position, vec3 normal, PhongMaterial phong, out vec3 diffuseIrradiance,
              out vec3 specularRadiance)
{
    vec3 N = normalize(normal);
    vec3 V = normalize(gsParams.uEye - position);
    diffuseIrradiance = vec3(0.0);
    specularRadiance = vec3(0.0);
    for (int i = 0; i < gsParams.uPointLightCount; ++i)
    {
        vec3 diffuse;
        vec3 specular;
        evaluatePhongPointLight(position, N, V, phong,
                                gsParams.uPointLightPositions[i], gsParams.uPointLightSources[i], false,
                           diffuse, specular);
        float visibility = i == uShadowLightIndex ? pointShadow(position, N) : 1.0;
        diffuseIrradiance += diffuse * visibility;
        specularRadiance += specular * visibility;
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
    vec4 pbr = gsIn[0].metallicMicroOcclusionAOOpacity;
    vec4 baseColorRoughness = gsIn[0].baseColorRoughness;
    PhongMaterial phong = pbrToPhong(baseColorRoughness.rgb, pbr.x, baseColorRoughness.a, pbr.z, pbr.y);
    vec3 kd = phong.kd;
    phong.kd = vec3(1.0); // Interpolate only diffuse irradiance; the fragment applies color and texture.
    directAt(faceCenter, geometric, phong, faceDiffuseIrradiance, faceSpecular);
    for (int vertex = 0; vertex < 3; ++vertex)
    {
        gl_Position = gl_in[vertex].gl_Position;
        gsOut.shadingNormal = gsIn[vertex].shadingNormal;
        gsOut.uv = gsIn[vertex].uv;
        gsOut.kd = kd;
        gsOut.ka = phong.ka;
        gsOut.emissive = gsIn[0].emissiveTilingX.rgb;
        gsOut.tiling = vec2(gsIn[0].emissiveTilingX.a, gsIn[0].tilingY.x);
        gsOut.geometricNormal = geometric;
        directAt(gsIn[vertex].worldPosition,
            normalize(gsIn[vertex].shadingNormal), phong,
            gsOut.vertexDiffuseIrradiance, gsOut.vertexSpecular);
        gsOut.faceDiffuseIrradiance = faceDiffuseIrradiance;
        gsOut.faceSpecular = faceSpecular;
        EmitVertex();
    }
    EndPrimitive();
}
