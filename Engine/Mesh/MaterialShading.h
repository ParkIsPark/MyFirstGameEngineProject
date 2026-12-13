#pragma once
#include "Material.h"
#include <algorithm>
#include <cmath>

struct FPhongMaterial
{
    glm::vec3 kd, ks;
    float shininess;
    glm::vec3 ka, km;
    float microOcclusion;
};

inline FPhongMaterial ToPhong(const glm::vec3& baseColor, float metallic, float roughness,
                             float ao, float microOcclusion, float specular)
{
    const float metal = glm::clamp(metallic, 0.0f, 1.0f);
    const float authoredRoughness = glm::clamp(roughness, 0.0f, 1.0f);
    const float rough = std::max(authoredRoughness, 0.045f);
    const glm::vec3 kd = baseColor * (1.0f - metal);
    const glm::vec3 f0 = glm::mix(glm::vec3(0.08f * glm::clamp(specular, 0.0f, 1.0f)), baseColor, metal);
    return {kd, f0, glm::clamp(2.0f / (rough * rough) - 2.0f, 1.0f, 8192.0f),
            kd * ao, f0 * ((1.0f - authoredRoughness) * (1.0f - authoredRoughness)), microOcclusion};
}

inline FPhongMaterial ToPhong(const Material& m)
{
    return ToPhong(m.baseColor, m.metallic, m.roughness, m.ao, m.microOcclusion, m.specular);
}

inline float PhongMirrorFactor(const FPhongMaterial& phong)
{
    return std::max(phong.km.x, std::max(phong.km.y, phong.km.z));
}

inline void FromPhong(Material& m, const glm::vec3& kd, const glm::vec3& ks,
                      float ns, const glm::vec3& km = glm::vec3(0.0f))
{
    const auto lum = [](const glm::vec3& c) { return glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f)); };
    m.roughness = glm::clamp(std::sqrt(2.0f / (std::max(ns, 0.0f) + 2.0f)), 0.0f, 1.0f);
    const float span = std::max(ks.x, std::max(ks.y, ks.z)) - std::min(ks.x, std::min(ks.y, ks.z));
    m.metallic = span > 0.1f && lum(ks) > 0.25f ? 1.0f : 0.0f;
    m.baseColor = m.metallic > 0.0f ? ks : kd;
    const float mirror = lum(km);
    if (std::max(km.x, std::max(km.y, km.z)) > 0.0f)
        m.roughness = std::min(m.roughness, 0.25f * (1.0f - glm::clamp(mirror, 0.0f, 1.0f)));
    if (mirror > 0.5f) { m.metallic = 1.0f; m.baseColor = km; }
    m.specular = m.metallic > 0.0f ? 0.5f : glm::clamp(lum(ks) / 0.08f, 0.0f, 1.0f);
}
