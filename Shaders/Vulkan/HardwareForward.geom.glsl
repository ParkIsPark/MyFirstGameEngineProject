#version 450
#extension GL_GOOGLE_include_directive : require
#include "ShadingModels.glsl"
invariant gl_Position;
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) in VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec4 tangent; vec2 uv; flat uvec2 identities; flat vec4 baseColorRoughness; flat vec4 metallicMicroOcclusionAOOpacity; flat vec4 emissiveTilingX; flat vec4 tilingY; } gsIn[];
const int MAX_POINT_LIGHTS = 16;
layout(std140) uniform GSParams { int uPointLightCount, uDirectionalLightBase, uDirectionalLightCount; vec3 uPointLightPositions[MAX_POINT_LIGHTS]; vec3 uPointLightSources[MAX_POINT_LIGHTS]; vec3 uPointLightRadii[MAX_POINT_LIGHTS]; vec3 uEye; vec3 uCameraBackward; int uOrthographic; int uHasNormalTexture; int uHasORMTexture; int uRepeatDiffuseTexture; } gsParams;
uniform sampler2D uNormalTexture;
uniform sampler2D uORMTexture;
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
    vec3 kdDelta;
    vec3 kaDelta;
    flat vec3 faceKdDelta;
    flat vec3 faceKaDelta;
    flat vec3 emissive;
    flat vec2 tiling;
} gsOut;

uniform samplerCube uShadowCube;
layout(std140) uniform GSShadow { vec3 uShadowLightPosition; float uShadowNear, uShadowFar, uShadowTexel; int uShadowLightIndex;
    mat4 uSunMatrix;
    float uSunTexel, uSunDepthScale;
    int uSunShadowIndex;
};
#include "DirectionalShadow.glsl"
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

void directAt(vec3 position, vec3 normal, vec3 geometric, PhongMaterial phong, out vec3 diffuseIrradiance,
              out vec3 specularRadiance)
{
    vec3 N = normalize(normal);
    vec3 V = gsParams.uOrthographic != 0 ? gsParams.uCameraBackward : normalize(gsParams.uEye - position);
#ifdef TESSELLATED
    vec3 shadowNormal = geometric;
#else
    vec3 shadowNormal = N;
#endif
    diffuseIrradiance = vec3(0.0);
    specularRadiance = vec3(0.0);
    for (int i = 0; i < gsParams.uPointLightCount; ++i)
    {
        vec3 diffuse;
        vec3 specular;
        evaluatePointLight(position, N, V, phong,
                                gsParams.uPointLightPositions[i], gsParams.uPointLightSources[i], gsParams.uPointLightRadii[i].x, false,
                           diffuse, specular);
        float visibility = i == uShadowLightIndex ? pointShadow(position, shadowNormal) : 1.0;
        diffuseIrradiance += diffuse * visibility;
        specularRadiance += specular * visibility;
    }
    for (int i = gsParams.uDirectionalLightBase; i < gsParams.uDirectionalLightBase + gsParams.uDirectionalLightCount; ++i) {
        vec3 diffuse, specular;
        vec3 L = gsParams.uPointLightPositions[i];
        evaluateDirectionalLight(N, V, phong, L, gsParams.uPointLightSources[i], false, diffuse, specular);
#ifdef TESSELLATED
        float visibility = i == uSunShadowIndex ? directionalShadow(position, shadowNormal, L, gsIn[0].tilingY.y) : 1.0;
#else
        float visibility = i == uSunShadowIndex ? directionalShadow(position, N, L, 0.0) : 1.0;
#endif
        diffuseIrradiance += diffuse * visibility;
        specularRadiance += specular * visibility;
    }
}
vec2 mapUV(vec2 uv) {
    uv *= vec2(gsIn[0].emissiveTilingX.a, gsIn[0].tilingY.x);
    return gsParams.uRepeatDiffuseTexture != 0 ? fract(uv) : clamp(uv, 0.0, 1.0);
}
PhongMaterial phongAt(vec2 uv, vec4 base, vec4 pbr) {
    if (gsParams.uHasORMTexture != 0) {
        vec3 orm = textureLod(uORMTexture, mapUV(uv), 0.0).rgb;
        pbr.z *= orm.r; base.a *= orm.g; pbr.x *= orm.b;
    }
    return pbrToPhong(base.rgb, pbr.x, base.a, pbr.z, pbr.y, gsIn[0].tilingY.z);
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
    PhongMaterial phong = pbrToPhong(baseColorRoughness.rgb, pbr.x, baseColorRoughness.a, pbr.z, pbr.y, gsIn[0].tilingY.z);
    vec3 kd = phong.kd;
    PhongMaterial facePhong = phongAt((gsIn[0].uv + gsIn[1].uv + gsIn[2].uv) / 3.0, baseColorRoughness, pbr);
    vec3 faceKdDelta = facePhong.kd - phong.kd;
    vec3 faceKaDelta = facePhong.ka - phong.ka;
    facePhong.kd = vec3(1.0);
    directAt(faceCenter, geometric, geometric, facePhong, faceDiffuseIrradiance, faceSpecular);
    for (int vertex = 0; vertex < 3; ++vertex)
    {
        gl_Position = gl_in[vertex].gl_Position;
        vec3 vertexNormal = normalize(gsIn[vertex].shadingNormal);
        if (gsParams.uHasNormalTexture != 0) {
            vec3 t = normalize(gsIn[vertex].tangent.xyz - vertexNormal * dot(vertexNormal, gsIn[vertex].tangent.xyz));
            vec3 b = cross(vertexNormal, t) * gsIn[vertex].tangent.w;
            vec2 uv = gsIn[vertex].uv * vec2(gsIn[vertex].emissiveTilingX.a, gsIn[vertex].tilingY.x);
            uv = gsParams.uRepeatDiffuseTexture != 0 ? fract(uv) : clamp(uv, 0.0, 1.0);
            vec3 mapped = textureLod(uNormalTexture, uv, 0.0).xyz * 2.0 - 1.0;
            mapped.y = -mapped.y; // green-up points toward the top image row (-V)
            vertexNormal = normalize(mat3(t, b, vertexNormal) * mapped);
        }
        gsOut.shadingNormal = vertexNormal;
        gsOut.uv = gsIn[vertex].uv;
        PhongMaterial vertexPhong = phongAt(gsIn[vertex].uv, baseColorRoughness, pbr);
        gsOut.kd = kd;
        gsOut.ka = phong.ka;
        gsOut.kdDelta = vertexPhong.kd - kd;
        gsOut.kaDelta = vertexPhong.ka - phong.ka;
        gsOut.faceKdDelta = faceKdDelta;
        gsOut.faceKaDelta = faceKaDelta;
        vertexPhong.kd = vec3(1.0);
        gsOut.emissive = gsIn[0].emissiveTilingX.rgb;
        gsOut.tiling = vec2(gsIn[0].emissiveTilingX.a, gsIn[0].tilingY.x);
        gsOut.geometricNormal = geometric;
        directAt(gsIn[vertex].worldPosition,
            vertexNormal, geometric, vertexPhong,
            gsOut.vertexDiffuseIrradiance, gsOut.vertexSpecular);
        gsOut.faceDiffuseIrradiance = faceDiffuseIrradiance;
        gsOut.faceSpecular = faceSpecular;
        EmitVertex();
    }
    EndPrimitive();
}
