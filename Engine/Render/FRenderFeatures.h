#pragma once
#include <optional>
#include <algorithm>

enum class ERayTracingBackend
{
    Auto,
    CompatibleGL33,
    ComputeGL43,
};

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
    ERayTracingBackend rayTracingBackend = ERayTracingBackend::Auto;
};

struct FRenderFeatureOverrides
{
    std::optional<int> shadingModel;
    std::optional<bool> shadows, rayTracing, rayTracedShadows, rayTracedGI,
                        rayTracedReflections, rayTracedTranslucency;
    std::optional<ERayTracingBackend> rayTracingBackend;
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
    result.shadingModel = std::clamp(overrides.shadingModel.value_or(viewportShading.value_or(profileShading)), 0, 2);
    auto& f = result.features;
    f.hardwareRaster = true;
    f.shadows = overrides.shadows.value_or(f.shadows);
    f.rayTracing = overrides.rayTracing.value_or(f.rayTracing);
    f.rayTracedShadows = overrides.rayTracedShadows.value_or(f.rayTracedShadows);
    f.rayTracedGI = overrides.rayTracedGI.value_or(f.rayTracedGI);
    f.rayTracedReflections = overrides.rayTracedReflections.value_or(f.rayTracedReflections);
    f.rayTracedTranslucency = overrides.rayTracedTranslucency.value_or(f.rayTracedTranslucency);
    f.rayTracingBackend = overrides.rayTracingBackend.value_or(f.rayTracingBackend);
    if (result.shadingModel < 2) f.rayTracing = false;
    return result;
}
