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
