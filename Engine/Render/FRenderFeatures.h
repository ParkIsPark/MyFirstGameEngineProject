#pragma once
#include <optional>
#include <algorithm>

// Keep the historical Phong fallback for unknown mode IDs above the valid range.
inline int SanitizeShadingModel(int value)
{
    return value == 3 ? value : std::clamp(value, 0, 2);
}

enum class ELegacyRendererOverride
{
    None,
    SoftwareRasterizer,
    PureGPURayTracer,
};

struct FRenderFeatures
{
    bool hardwareRaster = true;
    bool shadows = true;
    bool rayTracing = false;
    bool rayTracedShadows = true;
    bool rayTracedGI = true;
    bool rayTracedReflections = true;
    bool rayTracedTranslucency = true;
};

struct FRenderFeatureOverrides
{
    std::optional<int> shadingModel;
    std::optional<bool> shadows, rayTracing, rayTracedShadows, rayTracedGI,
                        rayTracedReflections, rayTracedTranslucency;
};

struct FResolvedRenderFeatures
{
    FRenderFeatures features;
    int shadingModel = 2;
};

inline FResolvedRenderFeatures ResolveRenderFeatures(
    const FRenderFeatures& profile, int profileShading,
    std::optional<int> viewportShading, const FRenderFeatureOverrides& overrides)
{
    FResolvedRenderFeatures result;
    result.features = profile;
    result.shadingModel = SanitizeShadingModel(overrides.shadingModel.value_or(viewportShading.value_or(profileShading)));
    auto& f = result.features;
    f.hardwareRaster = true;
    f.shadows = overrides.shadows.value_or(f.shadows);
    f.rayTracing = overrides.rayTracing.value_or(f.rayTracing);
    f.rayTracedShadows = overrides.rayTracedShadows.value_or(f.rayTracedShadows);
    f.rayTracedGI = overrides.rayTracedGI.value_or(f.rayTracedGI);
    f.rayTracedReflections = overrides.rayTracedReflections.value_or(f.rayTracedReflections);
    f.rayTracedTranslucency = overrides.rayTracedTranslucency.value_or(f.rayTracedTranslucency);
    if (result.shadingModel < 2) f.rayTracing = false;
    return result;
}
