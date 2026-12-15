#include "FConsoleManager.h"
#include "FRenderQualityCVars.h"
#include "FRenderQualitySettings.h"
#include "FIniFile.h"
#include <cassert>
#include <sstream>
#include <stdexcept>

int main() {
    auto& manager = FConsoleManager::Get();
    auto* variable = manager.RegisterConsoleVariable("test.Counter", 0, "test");
    int calls = 0;
    manager.RegisterConsoleVariableSink([&calls] { ++calls; });
    variable->Set("1"); variable->Set("2"); variable->Set("3");
    assert(calls == 0);
    manager.CallAllConsoleVariableSinks();
    assert(calls == 1);

    auto* device = manager.RegisterConsoleVariable("test.Device", "", "device name");
    assert(device->GetString().empty());
    device->Set("AMD");
    assert(device->GetString() == "AMD");
    assert(manager.FindConsoleVariable("test.Device") == device);
    manager.CallAllConsoleVariableSinks();
    assert(calls == 2);
    variable->Set("3");
    manager.CallAllConsoleVariableSinks();
    assert(calls == 2);

    int observed = 0;
    manager.RegisterConsoleVariableSink([count = 0, &observed]() mutable { observed = ++count; });
    variable->Set("4");
    manager.CallAllConsoleVariableSinks();
    assert(observed == 1);
    variable->Set("5");
    manager.CallAllConsoleVariableSinks();
    assert(observed == 2);
    int failed=0, healthy=0;
    const auto bad=manager.RegisterConsoleVariableSink([&] { ++failed; throw std::runtime_error("sink failure"); });
    const auto good=manager.RegisterConsoleVariableSink([&] { ++healthy; });
    variable->Set("6"); manager.CallAllConsoleVariableSinks();
    variable->Set("7"); manager.CallAllConsoleVariableSinks();
    assert(failed==1 && healthy==2);
    manager.UnregisterSink(bad); manager.UnregisterSink(good);

    FRenderQualityCVars::Register("Editor");
    FIniFile ini;
    ini.Parse("[Editor]\nSSAA=2\nAmbientStrength=1.25\nGISamples=7\nGIBounces=2\nGIStrength=1.5\nReflectionStrength=0.4\nShininess=48\nShadowSamples=8\nShadowSoftness=0.1\nExposureEV=2\nTemporalFrames=16\nAnisotropy=4\n");
    FRenderQuality input = ReadRenderQuality(ini, "Editor", FRenderQuality{});
    FRenderQualityCVars::Write("Editor", input);
    std::ostringstream output;
    WriteRenderQuality(output, "Editor", FRenderQualityCVars::Read("Editor"));
    FIniFile restored; restored.Parse(output.str());
    FRenderQuality result = ReadRenderQuality(restored, "Editor", FRenderQuality{});
    assert(input.ssaa == result.ssaa && input.ambientStrength == result.ambientStrength);
    assert(input.giSamples == result.giSamples && input.giBounces == result.giBounces);
    assert(input.giStrength == result.giStrength && input.reflStrength == result.reflStrength);
    assert(input.shininess == result.shininess && input.shadowSamples == result.shadowSamples);
    assert(input.shadowSoftness == result.shadowSoftness && input.exposureEV == result.exposureEV);
    assert(input.temporalFrames == result.temporalFrames && input.anisotropy == result.anisotropy);
}
