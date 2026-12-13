#ifndef SHADING_MODELS_GLSL
#define SHADING_MODELS_GLSL

#include "BRDF.glsl"

struct PhongMaterial {
    vec3 kd;
    vec3 ks;
    float shininess;
    vec3 ka;
    vec3 km;
    float microOcclusion;
};

vec3 materialF0(vec3 baseColor, float metal, float specular)
{
    return mix(vec3(0.08 * clamp(specular, 0.0, 1.0)), baseColor, metal);
}

PhongMaterial pbrToPhong(vec3 baseColor, float metallic, float roughness,
                         float ao, float microOcclusion, float specular)
{
    float metal = clamp(metallic, 0.0, 1.0);
    float authoredRoughness = clamp(roughness, 0.0, 1.0);
    float rough = max(authoredRoughness, BRDF_MIN_ROUGHNESS);
    vec3 kd = baseColor * (1.0 - metal);
    vec3 f0 = materialF0(baseColor, metal, specular);
    float smoothness = 1.0 - authoredRoughness;
    return PhongMaterial(kd, f0, clamp(2.0 / (rough * rough) - 2.0, 1.0, 8192.0),
                         kd * ao, f0 * (smoothness * smoothness), microOcclusion);
}

void PhongBxDF(PhongMaterial material, vec3 N, vec3 L, vec3 V, vec3 incident,
               bool normalizedSpecular, out vec3 diffuse, out vec3 specular)
{
    float NoL = max(dot(N, L), 0.0);
    diffuse = material.kd * incident * NoL;
    vec3 H = normalize(L + V);
    float n = material.shininess;
    // pi * D_Blinn / 4, expressed in terms of the clamped Phong exponent.
    // Flat and Gouraud keep the original forward lobe for backend parity.
    float normalization = normalizedSpecular ? (n + 2.0) / 8.0 : 1.0;
    specular = NoL > 0.0 ? material.ks * material.microOcclusion * incident *
        (normalization * BlinnLobe(max(dot(N, H), 0.0), n)) : vec3(0.0);
}

struct PbrMaterial {
    vec3 kd;
    vec3 f0;
    vec3 ka;
    float roughness;
    float microOcclusion;
};

PbrMaterial makePbrMaterial(vec3 baseColor, float metallic, float roughness,
                            float ao, float microOcclusion, float specular)
{
    float metal = clamp(metallic, 0.0, 1.0);
    vec3 kd = baseColor * (1.0 - metal);
    return PbrMaterial(kd, materialF0(baseColor, metal, specular), kd * ao,
                       clamp(roughness, 0.0, 1.0), microOcclusion);
}

void CookTorranceBxDF(PbrMaterial material, vec3 N, vec3 L, vec3 V, vec3 incident,
                      out vec3 diffuse, out vec3 specular)
{
    float NoL = max(dot(N, L), 0.0);
    float NoV = max(dot(N, V), 0.0);
    diffuse = material.kd * incident * NoL;
    specular = vec3(0.0);
    vec3 sum = L + V;
    if (NoL <= 0.0 || NoV <= 0.0 || dot(sum, sum) <= 1.0e-12) return;
    vec3 H = normalize(sum);
    float NoH = clamp(dot(N, H), 0.0, 1.0);
    float VoH = clamp(dot(V, H), 0.0, 1.0);
    float D = D_GGX(NoH, material.roughness);
    float G = G_CookTorrance(NoH, NoV, NoL, VoH);
    vec3 F = F_Schlick(material.f0, VoH);
    // Light units absorb Lambert's 1/pi. Cancel NoL against incident irradiance.
    specular = (BRDF_PI * F * D * G / (4.0 * NoV)) * incident * material.microOcclusion;
}

float pbrReflectionBlend(PbrMaterial material, float strength)
{
    float smoothness = 1.0 - material.roughness;
    return strength * (smoothness * smoothness);
}

vec3 pbrMirrorWeight(PbrMaterial material, float NoV)
{
    return F_Schlick(material.f0, clamp(NoV, 0.0, 1.0)) * material.microOcclusion;
}

#if SHADING_PBR
#define LightingMaterial PbrMaterial
#define makeLightingMaterial makePbrMaterial
#else
#define LightingMaterial PhongMaterial
#define makeLightingMaterial pbrToPhong
#endif

void evaluateDirectionalLight(vec3 N, vec3 V, LightingMaterial material,
                              vec3 L, vec3 incident, bool normalizedSpecular,
                              out vec3 diffuse, out vec3 specular)
{
#if SHADING_PBR
    CookTorranceBxDF(material, N, L, V, incident, diffuse, specular);
#else
    PhongBxDF(material, N, L, V, incident, normalizedSpecular, diffuse, specular);
#endif
}

void pointLightIncident(vec3 position, vec3 lightPosition, vec3 lightSource, float radius,
                        out vec3 L, out vec3 incident)
{
    vec3 toLight = lightPosition - position;
    float distanceSquared = dot(toLight, toLight);
    L = distanceSquared > 1.0e-12 ? toLight * inversesqrt(distanceSquared) : vec3(0.0, 1.0, 0.0);
    incident = lightSource / max(distanceSquared, 0.01);
    if (radius > 0.0) {
        float ratio2 = distanceSquared / (radius * radius);
        float window = clamp(1.0 - ratio2 * ratio2, 0.0, 1.0);
        incident *= window * window;
    }
}

void evaluatePointLight(vec3 position, vec3 N, vec3 V, LightingMaterial material,
                        vec3 lightPosition, vec3 lightSource, float radius, bool normalizedSpecular,
                        out vec3 diffuse, out vec3 specular)
{
    vec3 L, incident;
    pointLightIncident(position, lightPosition, lightSource, radius, L, incident);
    evaluateDirectionalLight(N, V, material, L, incident, normalizedSpecular, diffuse, specular);
}

#endif
