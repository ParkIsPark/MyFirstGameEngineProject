#include "FRenderQualitySettings.h"

#include "FIniFile.h"
#include "FRenderMath.h"

#include <ostream>
#include <algorithm>

FRenderQuality ReadRenderQuality(
    const FIniFile& ini, const char* section, const FRenderQuality& defaults)
{
    FRenderQuality quality = defaults;
    quality.shadingModel = std::clamp(ini.GetInt(section, "ShadingModel", quality.shadingModel), 0, 2);
    quality.features.shadows = ini.GetInt(section, "Shadows", quality.features.shadows) != 0;
    quality.features.rayTracing = ini.GetInt(section, "RayTracing", quality.features.rayTracing) != 0;
    quality.features.rayTracedShadows = ini.GetInt(section, "RayTracedShadows", quality.features.rayTracedShadows) != 0;
    quality.features.rayTracedGI = ini.GetInt(section, "RayTracedGI", quality.features.rayTracedGI) != 0;
    quality.features.rayTracedReflections = ini.GetInt(section, "RayTracedReflections", quality.features.rayTracedReflections) != 0;
    quality.features.rayTracedTranslucency = ini.GetInt(section, "RayTracedTranslucency", quality.features.rayTracedTranslucency) != 0;
    const int backend = ini.GetInt(section, "RayTracingBackend", static_cast<int>(quality.features.rayTracingBackend));
    quality.features.rayTracingBackend = backend >= 0 && backend <= 2 ? static_cast<ERayTracingBackend>(backend) : ERayTracingBackend::Auto;
    quality.ssaa = ini.GetInt(section, "SSAA", quality.ssaa);
    quality.ambientStrength = ini.GetFloat(section, "AmbientStrength", quality.ambientStrength);
    quality.giSamples = ini.GetInt(section, "GISamples", quality.giSamples);
    quality.giBounces = ini.GetInt(section, "GIBounces", quality.giBounces);
    quality.giStrength = ini.GetFloat(section, "GIStrength", quality.giStrength);
    quality.reflStrength = ini.GetFloat(section, "ReflectionStrength", quality.reflStrength);
    quality.shininess = ini.GetFloat(section, "Shininess", quality.shininess);
    quality.shadowSamples = ini.GetInt(section, "ShadowSamples", quality.shadowSamples);
    quality.shadowMapResolution = ini.GetInt(section, "ShadowMapResolution", quality.shadowMapResolution);
    quality.shadowSoftness = ini.GetFloat(section, "ShadowSoftness", quality.shadowSoftness);
    quality.exposureEV = ini.GetFloat(section, "ExposureEV", quality.exposureEV);
    quality.temporalFrames = ini.GetInt(section, "TemporalFrames", quality.temporalFrames);
    quality.anisotropy = ini.GetFloat(section, "Anisotropy", quality.anisotropy);
    return SanitizeRenderQuality(quality);
}

void WriteRenderQuality(
    std::ostream& output, const char* section, const FRenderQuality& quality)
{
    output << '[' << section << "]\n"
           << "ShadingModel = " << quality.shadingModel << '\n'
           << "Shadows = " << quality.features.shadows << '\n'
           << "RayTracing = " << quality.features.rayTracing << '\n'
           << "RayTracedShadows = " << quality.features.rayTracedShadows << '\n'
           << "RayTracedGI = " << quality.features.rayTracedGI << '\n'
           << "RayTracedReflections = " << quality.features.rayTracedReflections << '\n'
           << "RayTracedTranslucency = " << quality.features.rayTracedTranslucency << '\n'
           << "RayTracingBackend = " << static_cast<int>(quality.features.rayTracingBackend) << '\n'
           << "SSAA = " << quality.ssaa << '\n'
           << "AmbientStrength = " << quality.ambientStrength << '\n'
           << "GISamples = " << quality.giSamples << '\n'
           << "GIBounces = " << quality.giBounces << '\n'
           << "GIStrength = " << quality.giStrength << '\n'
           << "ReflectionStrength = " << quality.reflStrength << '\n'
           << "Shininess = " << quality.shininess << '\n'
           << "ShadowSamples = " << quality.shadowSamples << '\n'
           << "ShadowMapResolution = " << quality.shadowMapResolution << '\n'
           << "ShadowSoftness = " << quality.shadowSoftness << '\n'
           << "ExposureEV = " << quality.exposureEV << '\n'
           << "TemporalFrames = " << quality.temporalFrames << '\n'
           << "Anisotropy = " << quality.anisotropy << '\n';
}
