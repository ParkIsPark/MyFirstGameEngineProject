#include "Material.h"
#include "MaterialShading.h"
#include "FArchive.h"

#include <cmath>
#include <algorithm>
#include <atomic>
#include <limits>
#include <stdexcept>

namespace
{
std::atomic<std::uint64_t> GNextMaterialRuntimeRevision{1};

std::uint64_t NextMaterialRuntimeRevision()
{
    const std::uint64_t revision =
        GNextMaterialRuntimeRevision.fetch_add(1, std::memory_order_relaxed);
    if (revision == 0 || revision == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("Material runtime revision exhausted");
    return revision;
}
}

Material::Material()
    : runtimeRevision_(NextMaterialRuntimeRevision())
{
}

void Material::MarkRuntimeDirty()
{
    runtimeRevision_ = NextMaterialRuntimeRevision();
}

void Material::SanitizeOptics()
{
    specular = glm::clamp(specular, 0.0f, 1.0f);
    opacity = glm::clamp(opacity, 0.0f, 1.0f);
    refraction = glm::clamp(refraction, 1.0f, 2.42f);
    transmittanceColor = glm::clamp(
        transmittanceColor, glm::vec3(0.0001f), glm::vec3(1.0f));
    transmittanceDistance = std::max(transmittanceDistance, 0.0001f);
}

// PBR fields + texture metadata (path / wrap / tiling).
// Texture pixels are never serialized here — only the Content-relative path;
// CPU/GL texture data stays runtime-only.
void Material::Serialize(FArchive& ar)
{
    if (ar.IsLoading()) specular = 0.5f;
    if (ar.IsLoading() && !ar.HasField("baseColor") && !ar.HasField("metallic") &&
        !ar.HasField("roughness") && (ar.HasField("kd") || ar.HasField("ks") ||
        ar.HasField("shininess") || ar.HasField("km")))
    {
        glm::vec3 kd(1.0f), ks(0.04f), km(0.0f), ka(0.2f);
        float ns = 0.0f;
        ar.Color("kd", kd); ar.Color("ks", ks); ar.Color("ka", ka);
        ar.Field("shininess", ns); ar.Color("km", km);
        FromPhong(*this, kd, ks, ns, km);
    }
    ar.Color("baseColor", baseColor);
    ar.Field("metallic", metallic);
    ar.Field("specular", specular);
    ar.Field("roughness", roughness);
    ar.Field("ao", ao);
    ar.Field("microOcclusion", microOcclusion);
    ar.Color("emissive", emissive);
    if (ar.IsLoading() && !ar.HasField("baseColorTex")) ar.Field("diffuseTex", diffuseTexPath);
    ar.Field("baseColorTex", diffuseTexPath);
    ar.Field("normalTex", normalTexPath);
    ar.Field("ormTex", ormTexPath);
    ar.Field("emissiveTex", emissiveTexPath);
    ar.Field("displacementTex", displacementTexPath);
    ar.Field("bTessellation", bTessellation);
    ar.Field("displacementMagnitude", displacementMagnitude);
    ar.Field("displacementCenter", displacementCenter);
    int wm = static_cast<int>(wrapMode);
    ar.Field("wrap", wm);
    wrapMode = static_cast<EWrapMode>(wm);     // no-op when saving
    ar.Field("uvTiling", uvTiling);

    std::string blend = blendMode == EMaterialBlendMode::Translucent
        ? "Translucent" : "Opaque";
    ar.Field("blendMode", blend);
    if (ar.IsLoading())
        blendMode = blend == "Translucent"
            ? EMaterialBlendMode::Translucent : EMaterialBlendMode::Opaque;
    // Before forward blending, serialized translucent optics always meant glass.
    if (ar.IsLoading() && !ar.HasField("rayTracedGlass"))
        rayTracedGlass = blendMode == EMaterialBlendMode::Translucent && ar.HasField("refraction");
    ar.Field("rayTracedGlass", rayTracedGlass);
    // Pre-Specular files stored generic roughness even though glass was always smooth.
    if (ar.IsLoading() && rayTracedGlass && !ar.HasField("specular"))
        roughness = 0.045f;
    ar.Field("opacity", opacity);
    ar.Field("refraction", refraction);
    ar.Color("transmittanceColor", transmittanceColor);
    ar.Field("transmittanceDistance", transmittanceDistance);
    ar.Field("castRayTracedShadows", castRayTracedShadows);
    ar.Field("twoSided", twoSided);
    if (ar.IsLoading())
    {
        SanitizeOptics();
        MarkRuntimeDirty();
    }
}

glm::vec3 Material::SampleDiffuse(glm::vec2 uv) const
{
    if (texData.empty() || texWidth <= 0 || texHeight <= 0) return ToPhong(*this).kd;

    uv *= uvTiling;
    if (wrapMode == EWrapMode::Repeat) { uv.x -= std::floor(uv.x); uv.y -= std::floor(uv.y); }
    else                               { uv.x = glm::clamp(uv.x, 0.0f, 1.0f); uv.y = glm::clamp(uv.y, 0.0f, 1.0f); }

    const int ch = texChannels > 0 ? texChannels : 3;
    const float fx = uv.x * (texWidth  - 1);
    const float fy = uv.y * (texHeight - 1);
    const int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
    const int x1 = std::min(x0 + 1, texWidth  - 1), y1 = std::min(y0 + 1, texHeight - 1);
    const float tx = fx - x0, ty = fy - y0;

    auto texel = [&](int x, int y) -> glm::vec3
    {
        const size_t idx = ((size_t)y * texWidth + x) * ch;
        glm::vec3 c(0.0f);
        if (idx + 2 < texData.size())
            c = glm::vec3(texData[idx], texData[idx + 1], texData[idx + 2]) / 255.0f;
        else if (idx < texData.size())
            c = glm::vec3(texData[idx] / 255.0f);
        return glm::pow(c, glm::vec3(2.2f));     // sRGB -> linear
    };

    const glm::vec3 cx0 = glm::mix(texel(x0, y0), texel(x1, y0), tx);
    const glm::vec3 cx1 = glm::mix(texel(x0, y1), texel(x1, y1), tx);
    return glm::mix(cx0, cx1, ty);
}
