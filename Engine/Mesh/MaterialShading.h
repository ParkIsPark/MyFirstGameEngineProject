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

inline FPhongMaterial ToPhong(const Material& m)
{
    const float metal = glm::clamp(m.metallic, 0.0f, 1.0f);
    const float authoredRoughness = glm::clamp(m.roughness, 0.0f, 1.0f);
    const float rough = std::max(authoredRoughness, 0.045f);
    const glm::vec3 kd = m.baseColor * (1.0f - metal);
    const glm::vec3 f0 = glm::mix(glm::vec3(0.04f), m.baseColor, metal);
    return {kd, f0, glm::clamp(2.0f / (rough * rough) - 2.0f, 1.0f, 8192.0f),
            kd * m.ao, f0 * ((1.0f - authoredRoughness) * (1.0f - authoredRoughness)), m.microOcclusion};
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
}
