uniform samplerCube uShadowCube;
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
