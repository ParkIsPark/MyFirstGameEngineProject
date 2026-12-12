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

PhongMaterial pbrToPhong(vec3 baseColor, float metallic, float roughness,
                         float ao, float microOcclusion)
{
    float metal = clamp(metallic, 0.0, 1.0);
    float authoredRoughness = clamp(roughness, 0.0, 1.0);
    float rough = max(authoredRoughness, BRDF_MIN_ROUGHNESS);
    vec3 kd = baseColor * (1.0 - metal);
    vec3 f0 = mix(vec3(0.04), baseColor, metal);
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

// P1 adds CookTorranceBxDF and selects it for the deferred/ray permutation.
void evaluatePhongPointLight(vec3 position, vec3 N, vec3 V, PhongMaterial material,
                             vec3 lightPosition, vec3 lightSource, bool normalizedSpecular,
                             out vec3 diffuse, out vec3 specular)
{
    vec3 toLight = lightPosition - position;
    float distanceSquared = dot(toLight, toLight);
    vec3 L = distanceSquared > 1.0e-12 ? toLight * inversesqrt(distanceSquared) : vec3(0.0, 1.0, 0.0);
    vec3 incident = lightSource / max(distanceSquared, 0.01);
    PhongBxDF(material, N, L, V, incident, normalizedSpecular, diffuse, specular);
}

#endif
