#version 450
invariant gl_Position;
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) in VS_OUT { vec3 worldPosition; vec3 shadingNormal; vec2 uv; flat uvec2 identities; flat vec4 albedoShininess; flat vec4 ambientMirror; flat vec4 specularTilingX; flat vec4 emissiveTilingY; } gsIn[];
const int MAX_POINT_LIGHTS = 16;
layout(std140) uniform GSParams { int uPointLightCount; vec3 uPointLightPositions[MAX_POINT_LIGHTS]; vec3 uPointLightSources[MAX_POINT_LIGHTS]; vec3 uEye; } gsParams;
layout(location = 0) out GS_OUT {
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

void evaluatePointLight(vec3 position, vec3 normal, vec3 viewDirection,
                        vec3 albedo, vec3 specularColor, float shininess,
                        vec3 lightPosition, vec3 lightSource,
                        out vec3 diffuse, out vec3 specular)
{
    vec3 toLight = lightPosition - position;
    float rawDistanceSquared = dot(toLight, toLight);
    float distanceSquared = max(rawDistanceSquared, 0.01);
    vec3 L = rawDistanceSquared > 1.0e-12
        ? toLight * inversesqrt(rawDistanceSquared) : vec3(0.0, 1.0, 0.0);
    vec3 H = normalize(L + viewDirection);
    vec3 incident = lightSource / distanceSquared;
    float NdotL = max(dot(normal, L), 0.0);
    diffuse = albedo * incident * NdotL;
    specular = NdotL > 0.0 ? specularColor * incident *
        pow(max(dot(normal, H), 0.0), max(shininess, 1.0)) : vec3(0.0);
}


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

void directAt(vec3 position, vec3 normal, out vec3 diffuseIrradiance,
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
        evaluatePointLight(position, N, V, vec3(1.0), gsIn[0].specularTilingX.rgb, gsIn[0].albedoShininess.a,
                           gsParams.uPointLightPositions[i], gsParams.uPointLightSources[i],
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
