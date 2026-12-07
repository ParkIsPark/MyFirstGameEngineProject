#include "FRenderQualityCVars.h"
#include "FConsoleManager.h"
#include <string>
#include <sstream>
#include <iomanip>
#include <limits>

namespace {
template<class T> std::string ToString(T value) { std::ostringstream out; out << std::setprecision(std::numeric_limits<float>::max_digits10) << value; return out.str(); }
std::string Name(const char* profile, const char* field) { return std::string("r.") + profile + "." + field; }
}
void FRenderQualityCVars::Register(const char* profile) {
    FRenderQuality q;
    auto& manager = FConsoleManager::Get();
    manager.RegisterConsoleVariable("r.RenderThread", 0, "Render thread mode");
    manager.RegisterConsoleVariable(Name(profile, "ShadingModel").c_str(), q.shadingModel, "Shading model: 0 Flat, 1 Gouraud, 2 Phong");
    manager.RegisterConsoleVariable(Name(profile, "Shadows").c_str(), q.features.shadows, "Raster shadows");
    manager.RegisterConsoleVariable(Name(profile, "RayTracing").c_str(), q.features.rayTracing, "Ray effects");
    manager.RegisterConsoleVariable(Name(profile, "RayTracedShadows").c_str(), q.features.rayTracedShadows, "Ray shadows");
    manager.RegisterConsoleVariable(Name(profile, "RayTracedGI").c_str(), q.features.rayTracedGI, "Ray GI");
    manager.RegisterConsoleVariable(Name(profile, "RayTracedReflections").c_str(), q.features.rayTracedReflections, "Ray reflections");
    manager.RegisterConsoleVariable(Name(profile, "RayTracedTranslucency").c_str(), q.features.rayTracedTranslucency, "Ray translucency");
    manager.RegisterConsoleVariable(Name(profile, "RayTracingBackend").c_str(), static_cast<int>(q.features.rayTracingBackend), "Ray backend: 0 Auto, 1 Compatible, 2 Compute");
    manager.RegisterConsoleVariable(Name(profile, "SSAA").c_str(), q.ssaa, "Render quality");
    manager.RegisterConsoleVariable(Name(profile, "AmbientStrength").c_str(), q.ambientStrength, "Render quality");
    manager.RegisterConsoleVariable(Name(profile, "GISamples").c_str(), q.giSamples, "Render quality");
    manager.RegisterConsoleVariable(Name(profile, "GIBounces").c_str(), q.giBounces, "Render quality");
    manager.RegisterConsoleVariable(Name(profile, "GIStrength").c_str(), q.giStrength, "Render quality");
    manager.RegisterConsoleVariable(Name(profile, "ReflStrength").c_str(), q.reflStrength, "Render quality");
    manager.RegisterConsoleVariable(Name(profile, "Shininess").c_str(), q.shininess, "Render quality");
    manager.RegisterConsoleVariable(Name(profile, "ShadowSamples").c_str(), q.shadowSamples, "Render quality");
    manager.RegisterConsoleVariable(Name(profile, "ShadowMapResolution").c_str(), q.shadowMapResolution, "Render quality");
    manager.RegisterConsoleVariable(Name(profile, "ShadowSoftness").c_str(), q.shadowSoftness, "Render quality");
    manager.RegisterConsoleVariable(Name(profile, "ExposureEV").c_str(), q.exposureEV, "Render quality");
    manager.RegisterConsoleVariable(Name(profile, "TemporalFrames").c_str(), q.temporalFrames, "Render quality");
    manager.RegisterConsoleVariable(Name(profile, "Anisotropy").c_str(), q.anisotropy, "Render quality");
}
FRenderQuality FRenderQualityCVars::Read(const char* profile) {
    FRenderQuality q; auto& manager = FConsoleManager::Get();
    q.shadingModel = std::clamp(manager.FindConsoleVariable(Name(profile, "ShadingModel").c_str())->GetInt(),0,2);
    q.features.shadows = manager.FindConsoleVariable(Name(profile, "Shadows").c_str())->GetBool();
    q.features.rayTracing = manager.FindConsoleVariable(Name(profile, "RayTracing").c_str())->GetBool();
    q.features.rayTracedShadows = manager.FindConsoleVariable(Name(profile, "RayTracedShadows").c_str())->GetBool();
    q.features.rayTracedGI = manager.FindConsoleVariable(Name(profile, "RayTracedGI").c_str())->GetBool();
    q.features.rayTracedReflections = manager.FindConsoleVariable(Name(profile, "RayTracedReflections").c_str())->GetBool();
    q.features.rayTracedTranslucency = manager.FindConsoleVariable(Name(profile, "RayTracedTranslucency").c_str())->GetBool();
    const int backend = manager.FindConsoleVariable(Name(profile, "RayTracingBackend").c_str())->GetInt();
    q.features.rayTracingBackend = backend >= 0 && backend <= 2 ? static_cast<ERayTracingBackend>(backend) : ERayTracingBackend::Auto;
    q.ssaa = manager.FindConsoleVariable(Name(profile, "SSAA").c_str())->GetInt();
    q.ambientStrength = manager.FindConsoleVariable(Name(profile, "AmbientStrength").c_str())->GetFloat();
    q.giSamples = manager.FindConsoleVariable(Name(profile, "GISamples").c_str())->GetInt();
    q.giBounces = manager.FindConsoleVariable(Name(profile, "GIBounces").c_str())->GetInt();
    q.giStrength = manager.FindConsoleVariable(Name(profile, "GIStrength").c_str())->GetFloat();
    q.reflStrength = manager.FindConsoleVariable(Name(profile, "ReflStrength").c_str())->GetFloat();
    q.shininess = manager.FindConsoleVariable(Name(profile, "Shininess").c_str())->GetFloat();
    q.shadowSamples = manager.FindConsoleVariable(Name(profile, "ShadowSamples").c_str())->GetInt();
    q.shadowMapResolution = manager.FindConsoleVariable(Name(profile, "ShadowMapResolution").c_str())->GetInt();
    q.shadowSoftness = manager.FindConsoleVariable(Name(profile, "ShadowSoftness").c_str())->GetFloat();
    q.exposureEV = manager.FindConsoleVariable(Name(profile, "ExposureEV").c_str())->GetFloat();
    q.temporalFrames = manager.FindConsoleVariable(Name(profile, "TemporalFrames").c_str())->GetInt();
    q.anisotropy = manager.FindConsoleVariable(Name(profile, "Anisotropy").c_str())->GetFloat();
    return q;
}
void FRenderQualityCVars::Write(const char* profile, const FRenderQuality& q) {
    auto& manager = FConsoleManager::Get();
    manager.FindConsoleVariable(Name(profile, "ShadingModel").c_str())->Set(ToString(std::clamp(q.shadingModel,0,2)).c_str());
    manager.FindConsoleVariable(Name(profile, "Shadows").c_str())->Set(ToString(q.features.shadows).c_str());
    manager.FindConsoleVariable(Name(profile, "RayTracing").c_str())->Set(ToString(q.features.rayTracing).c_str());
    manager.FindConsoleVariable(Name(profile, "RayTracedShadows").c_str())->Set(ToString(q.features.rayTracedShadows).c_str());
    manager.FindConsoleVariable(Name(profile, "RayTracedGI").c_str())->Set(ToString(q.features.rayTracedGI).c_str());
    manager.FindConsoleVariable(Name(profile, "RayTracedReflections").c_str())->Set(ToString(q.features.rayTracedReflections).c_str());
    manager.FindConsoleVariable(Name(profile, "RayTracedTranslucency").c_str())->Set(ToString(q.features.rayTracedTranslucency).c_str());
    manager.FindConsoleVariable(Name(profile, "RayTracingBackend").c_str())->Set(ToString(static_cast<int>(q.features.rayTracingBackend)).c_str());
    manager.FindConsoleVariable(Name(profile, "SSAA").c_str())->Set(ToString(q.ssaa).c_str());
    manager.FindConsoleVariable(Name(profile, "AmbientStrength").c_str())->Set(ToString(q.ambientStrength).c_str());
    manager.FindConsoleVariable(Name(profile, "GISamples").c_str())->Set(ToString(q.giSamples).c_str());
    manager.FindConsoleVariable(Name(profile, "GIBounces").c_str())->Set(ToString(q.giBounces).c_str());
    manager.FindConsoleVariable(Name(profile, "GIStrength").c_str())->Set(ToString(q.giStrength).c_str());
    manager.FindConsoleVariable(Name(profile, "ReflStrength").c_str())->Set(ToString(q.reflStrength).c_str());
    manager.FindConsoleVariable(Name(profile, "Shininess").c_str())->Set(ToString(q.shininess).c_str());
    manager.FindConsoleVariable(Name(profile, "ShadowSamples").c_str())->Set(ToString(q.shadowSamples).c_str());
    manager.FindConsoleVariable(Name(profile, "ShadowMapResolution").c_str())->Set(ToString(q.shadowMapResolution).c_str());
    manager.FindConsoleVariable(Name(profile, "ShadowSoftness").c_str())->Set(ToString(q.shadowSoftness).c_str());
    manager.FindConsoleVariable(Name(profile, "ExposureEV").c_str())->Set(ToString(q.exposureEV).c_str());
    manager.FindConsoleVariable(Name(profile, "TemporalFrames").c_str())->Set(ToString(q.temporalFrames).c_str());
    manager.FindConsoleVariable(Name(profile, "Anisotropy").c_str())->Set(ToString(q.anisotropy).c_str());
}
