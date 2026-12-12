#include "FRenderMath.h"
#include "FRenderQuality.h"
#include "FRenderQualityCVars.h"
#include "FRenderQualitySettings.h"
#include "FIniFile.h"
#include "FConsoleManager.h"
#include <sstream>

#include <cassert>
#include <cmath>
#include <initializer_list>

namespace
{
bool Near(float a, float b, float epsilon = 0.0001f)
{
    return std::fabs(a - b) <= epsilon;
}

bool NearVec(const glm::vec3& a, const glm::vec3& b, float epsilon)
{
    return Near(a.x, b.x, epsilon) && Near(a.y, b.y, epsilon) &&
           Near(a.z, b.z, epsilon);
}
}

int main()
{
    assert(SanitizeShadingModel(-1) == 0 && SanitizeShadingModel(4) == 2);
    FRenderQuality profile;
    assert(profile.shadingModel==2 && !profile.features.rayTracing && profile.features.shadows);
    profile.features.rayTracing=true; profile.features.rayTracedGI=false;
    profile.exposureEV=1.25f;
    FRenderFeatureOverrides overrides;
    const auto editor=ResolveRenderFeatures(profile.features,profile.shadingModel,0,overrides);
    const auto game=ResolveRenderFeatures(profile.features,profile.shadingModel,std::nullopt,overrides);
    assert(editor.shadingModel==0 && !editor.features.rayTracing && profile.features.rayTracing);
    assert(game.shadingModel==2 && game.features.rayTracing && !game.features.rayTracedGI);
    overrides.rayTracing=false; overrides.shadingModel=1;
    const auto overridden=ResolveRenderFeatures(profile.features,profile.shadingModel,2,overrides);
    assert(overridden.shadingModel==1 && !overridden.features.rayTracing);
    FRenderQualityCVars::Register("QualityTest"); FRenderQualityCVars::Write("QualityTest",profile);
    const auto cvars=FRenderQualityCVars::Read("QualityTest");
    assert(cvars.features.rayTracing && !cvars.features.rayTracedGI && cvars.shadingModel==2 && Near(cvars.exposureEV, 1.25f));
    std::ostringstream output; WriteRenderQuality(output,"Game",profile);
    FIniFile ini; ini.Parse(output.str()); const auto loaded=ReadRenderQuality(ini,"Game",FRenderQuality{});
    assert(loaded.features.rayTracing && !loaded.features.rayTracedGI && loaded.shadingModel==2 && Near(loaded.exposureEV, 1.25f));
    profile.shadingModel = 3;
    FRenderQualityCVars::Write("QualityTest", profile);
    assert(FRenderQualityCVars::Read("QualityTest").shadingModel == 3);
    std::ostringstream pbrOutput; WriteRenderQuality(pbrOutput, "Game", profile);
    FIniFile pbrIni; pbrIni.Parse(pbrOutput.str());
    assert(ReadRenderQuality(pbrIni, "Game", FRenderQuality{}).shadingModel == 3);
    const auto pbr = ResolveRenderFeatures(profile.features, 2, 3, {});
    assert(pbr.shadingModel == 3 && pbr.features.rayTracing);
    FRenderQualityCVars::Register("EditorFocus"); FRenderQualityCVars::Register("GameFocus");
    auto& manager=FConsoleManager::Get(); int sinks=0;
    manager.CallAllConsoleVariableSinks();
    manager.RegisterConsoleVariableSink([&]{++sinks;});
    FRenderQuality editorProfile=FRenderQualityCVars::Read("EditorFocus");
    editorProfile.features.rayTracing=true; editorProfile.features.shadows=false;
    FRenderQualityCVars::Write("EditorFocus",editorProfile);
    assert(sinks==0); manager.CallAllConsoleVariableSinks(); manager.CallAllConsoleVariableSinks();
    assert(sinks==1 && FRenderQualityCVars::Read("EditorFocus").features.rayTracing);
    const auto untouchedGame=FRenderQualityCVars::Read("GameFocus");
    assert(!untouchedGame.features.rayTracing && untouchedGame.features.shadows);
    assert(ResolveRenderFeatures(untouchedGame.features,untouchedGame.shadingModel,std::nullopt,{}).shadingModel==2);
    FRenderQuality invalid;
    invalid.shadingModel = 99;
    invalid.features.hardwareRaster = false;
    invalid.ssaa = 7;
    invalid.shadowSamples = 0;
    invalid.shadowMapResolution = 123;
    invalid.giSamples = 99;
    invalid.giBounces = -2;
    invalid.temporalFrames = 1000;
    invalid.anisotropy = -1.0f;
    const FRenderQuality q = SanitizeRenderQuality(invalid);
    assert(q.shadingModel==2 && q.features.hardwareRaster);
    assert(q.ssaa == 2);
    assert(q.shadowSamples == 1);
    assert(q.shadowMapResolution == 1024);
    for (int size : {512,1024,2048}) { FRenderQuality value; value.shadowMapResolution=size; assert(SanitizeRenderQuality(value).shadowMapResolution==size); }
    assert(q.giSamples == 32);
    assert(q.giBounces == 0);
    assert(q.temporalFrames == 32);
    assert(q.anisotropy == 1.0f);
    assert(Near(PointLightAttenuation(1.0f), 1.0f));
    assert(Near(PointLightAttenuation(4.0f), 0.25f));
    assert(Near(PointLightAttenuation(16.0f), 0.0625f));
    assert(Near(SchlickFresnel(1.0f, 1.0f, 1.5f), 0.04f, 0.001f));
    assert(NearVec(BeerLambertFromTransmittance(
                       {0.5f, 0.25f, 1.0f}, 2.0f, 2.0f),
                   {0.5f, 0.25f, 1.0f}, 0.001f));
    assert(ACESFitted({4.0f, 2.0f, 1.0f}).r <= 1.0f);
    return 0;
}
