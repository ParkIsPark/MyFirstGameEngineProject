#version 450
layout(std140) uniform FSParams {
    int uHasSky;
    int uDepthView;
    vec3 uEye;
    vec3 uCameraRight;
    vec3 uCameraUp;
    vec3 uCameraBackward;
    vec4 uFrustum;
    float uNearDistance;
    vec3 uEnvironmentTint;
    vec3 uSkyHorizon;
    vec3 uSkyZenith;
    float uSkyExponent;
    float uAmbientStrength;
    int uPointLightCount;
    vec3 uPointLightPositions[16];
    vec3 uPointLightSources[16];
    vec3 uShadowLightPosition;
    float uShadowNear, uShadowFar, uShadowTexel;
    int uShadowLightIndex;
    int uShadowMaskMode;
};
layout(location=0) in vec2 vUV;
#if LIGHT_STAGE_INDIRECT || LIGHT_STAGE_DIRECT || LIGHT_STAGE_SHADOW_PROJECTION
layout(location = 0) out vec4 oSceneColor;
vec4 oEnvironmentAmbient;
vec4 oDirect;
#else
layout(location = 0) out vec4 oEnvironmentAmbient;
layout(location = 1) out vec4 oDirect;
#endif
uniform sampler2D uPositionCoverage;
uniform sampler2D uGeometricNormal;
uniform sampler2D uShadingNormalModel;
uniform sampler2D uAlbedoShininess;
uniform sampler2D uSpecularMirror;
uniform usampler2D uIdentity;
uniform sampler2D uPrecomputedLighting;
uniform sampler2D uEmissive;
uniform sampler2D uDepth;
uniform sampler2D uSky;
uniform sampler2D uShadowMask;
const int SHADOW_RASTER = 1;
const int SHADOW_RAY = 2;













const int MAX_POINT_LIGHTS = 16;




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

vec3 viewRay(vec2 uv)
{
    float x = mix(uFrustum.x, uFrustum.y, uv.x);
    float y = mix(uFrustum.z, uFrustum.w, uv.y);
    return normalize(-uNearDistance * uCameraBackward + x * uCameraRight + y * uCameraUp);
}
vec3 gradientSky(vec3 direction)
{
    float k = pow(clamp(direction.y * 0.5 + 0.5, 0.0, 1.0),
                  max(uSkyExponent, 0.01));
    return mix(uSkyHorizon, uSkyZenith, k);
}
vec3 skyColor(vec3 direction)
{
    if ((uHasSky == 0)) return gradientSky(direction);
    vec3 d = normalize(direction);
    // Longitude is undefined at the poles. Keep the same zero-longitude
    // convention used by the reference renderer instead of invoking atan(0,0).
    float longitude = (d.x == 0.0 && d.z == 0.0) ? 0.0 : atan(d.z, d.x);
    float u = longitude * 0.1591549431 + 0.5;
    float v = asin(clamp(d.y, -1.0, 1.0)) * 0.3183098862 + 0.5;
    return texture(uSky, vec2(u, v)).rgb;
}
vec3 ambientAt(vec3 normal, vec3 ambientCoefficient)
{
    vec3 N = normalize(normal);
    return ambientCoefficient * skyColor(N) * uEnvironmentTint *
           (0.5 * uAmbientStrength);
}
vec3 phongDirectAt(vec3 position, vec3 normal, vec3 albedo,
                   vec3 specularColor, float shininess, vec3 mask)
{
    vec3 N = normalize(normal);
    vec3 V = normalize(uEye - position);
    vec3 direct = vec3(0.0);
    for (int i = 0; i < uPointLightCount; ++i)
    {
        vec3 diffuse;
        vec3 specular;
        evaluatePointLight(position, N, V, albedo, specularColor, shininess,
                           uPointLightPositions[i], uPointLightSources[i],
                           diffuse, specular);
        float visibility = uShadowMaskMode == SHADOW_RASTER && i == uShadowLightIndex ? mask.r : 1.0;
        direct += (diffuse + specular) * visibility;
    }
    return uShadowMaskMode == SHADOW_RAY ? direct * mask : direct;
}
void rasterLighting()
{
    float depth = texture(uDepth, vec2(vUV.x, 1.0-vUV.y)).r;
    vec4 positionCoverage = texture(uPositionCoverage, vec2(vUV.x, 1.0-vUV.y));
    if (uDepthView != 0)
    {
        float value = positionCoverage.a > 0.5 ? clamp(1.0 - depth, 0.0, 1.0) : 0.0;
        oEnvironmentAmbient = vec4(vec3(value), 1.0);
        oDirect = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    if (positionCoverage.a <= 0.5)
    {
        oEnvironmentAmbient = vec4(skyColor(viewRay(vUV)), 1.0);
        oDirect = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    vec4 normalModel = texture(uShadingNormalModel, vec2(vUV.x, 1.0-vUV.y));
    vec4 geometricNormal = texture(uGeometricNormal, vec2(vUV.x, 1.0-vUV.y));
    vec4 precomputedLighting = texture(uPrecomputedLighting, vec2(vUV.x, 1.0-vUV.y));
    vec4 emissiveData = texture(uEmissive, vec2(vUV.x, 1.0-vUV.y));
    vec3 ambientCoefficient = vec3(geometricNormal.a,
                                   precomputedLighting.a,
                                   emissiveData.a);
    int model = int(normalModel.w + 0.5);
    vec3 ambientNormal = model == 0 ? geometricNormal.xyz : normalModel.xyz;
    oEnvironmentAmbient = vec4(
        ambientAt(ambientNormal, ambientCoefficient), 1.0);
    vec3 mask = uShadowMaskMode == 0 ? vec3(1.0) : texture(uShadowMask, vec2(vUV.x, 1.0-vUV.y)).rgb;
    if (model == 0 || model == 1)
    {
        oDirect = vec4(uShadowMaskMode == SHADOW_RAY ? precomputedLighting.rgb * mask : precomputedLighting.rgb, 1.0);
        return;
    }
    vec4 albedoShininess = texture(uAlbedoShininess, vec2(vUV.x, 1.0-vUV.y));
    vec4 specularMirror = texture(uSpecularMirror, vec2(vUV.x, 1.0-vUV.y));
    oDirect = vec4(phongDirectAt(
        positionCoverage.xyz, normalModel.xyz, albedoShininess.rgb,
        specularMirror.rgb, albedoShininess.a, mask), 1.0);
}

void main()
{
#if LIGHT_STAGE_SHADOW_PROJECTION
    vec2 uv = vec2(vUV.x, 1.0-vUV.y);
    vec4 positionCoverage = texture(uPositionCoverage, uv);
    vec3 normal = texture(uShadingNormalModel, uv).xyz;
    float visibility = positionCoverage.a > 0.5 ? pointShadow(positionCoverage.xyz, normalize(normal)) : 1.0;
    oSceneColor = vec4(vec3(visibility), 1.0);
#else
    rasterLighting();
#if LIGHT_STAGE_INDIRECT
    vec3 emissive = texture(uPositionCoverage, vec2(vUV.x, 1.0-vUV.y)).a > 0.5 ? texture(uEmissive, vec2(vUV.x, 1.0-vUV.y)).rgb : vec3(0.0);
    oSceneColor = vec4(emissive + oEnvironmentAmbient.rgb, 1.0);
#elif LIGHT_STAGE_DIRECT
    oSceneColor = vec4(oDirect.rgb, 0.0);
#endif
#endif
}
