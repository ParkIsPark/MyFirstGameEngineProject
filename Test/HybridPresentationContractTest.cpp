// Focused contract coverage for the shared HDR presentation path.
#include "FRenderMath.h"
#include "FRenderQuality.h"
#include "Shaders/HybridPresentationShaders.h"
#include "Shaders/SharedLightingShaderSource.h"
#include "UHybridPresentationPass.h"

#include <cassert>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace
{
bool Near(float lhs, float rhs)
{
    return std::fabs(lhs - rhs) < 0.0001f;
}

std::size_t CountOccurrences(const std::string& text, const char* needle)
{
    std::size_t count = 0;
    for (std::size_t offset = 0;
         (offset = text.find(needle, offset)) != std::string::npos;
         offset += std::char_traits<char>::length(needle))
        ++count;
    return count;
}

void CheckInternalRenderSize()
{
    const FInternalRenderSize one = ResolveInternalRenderSize(800, 450, 1, 4096);
    assert(one.width == 800 && one.height == 450);
    const FInternalRenderSize two = ResolveInternalRenderSize(800, 450, 2, 4096);
    assert(two.width == 1600 && two.height == 900);

    assert(ResolveInternalRenderSize(0, 450, 1, 4096).width == 0);
    assert(ResolveInternalRenderSize(800, 450, 3, 4096).width == 0);
    assert(ResolveInternalRenderSize(3000, 450, 2, 4096).width == 0);
    // The forward graph validates the already supersampled internal dimensions.
    const auto forwardInternal = ResolveInternalRenderSize(3000, 450, 2, 0x7fffffff);
    assert(forwardInternal.width == 6000 && forwardInternal.height == 900);
    assert(ResolveInternalRenderSize(forwardInternal.width, forwardInternal.height, 1, 4096).width == 0);
    assert(ResolveInternalRenderSize(0x40000000, 2, 2, 0x7fffffff).width == 0);
}

void CheckOpticalWeightsRemainEnergyBounded()
{
    const FMaterialOpticalWeights mirror = ResolveMaterialOpticalWeights(
        false, 1.0f, 1.0f, 1.0f, true);
    assert(Near(mirror.local, 0.0f));
    assert(Near(mirror.mirror, 1.0f));
    assert(Near(mirror.transmission, 0.0f));

    const FMaterialOpticalWeights glass = ResolveMaterialOpticalWeights(
        true, 0.0f, 1.0f, 1.0f, true);
    assert(Near(glass.local, 0.0f));
    assert(Near(glass.mirror, 0.0f));
    assert(Near(glass.transmission, 1.0f));
}

void CheckACESMonotonicity()
{
    const glm::vec3 low = ACESFitted(glm::vec3(0.25f));
    const glm::vec3 middle = ACESFitted(glm::vec3(1.0f));
    const glm::vec3 high = ACESFitted(glm::vec3(4.0f));
    assert(low.r < middle.r && middle.r < high.r);
    assert(high.r < 1.0f && high.r > 0.9f);
}

std::string ReadShader(const char* path)
{
    std::ifstream shader(path);
    assert(shader);
    return std::string(std::istreambuf_iterator<char>(shader), {});
}

void CheckSceneLinearFragment(const std::string& source, bool hasDepthPreview)
{
    for (const char* displayTransform : {"linearToSRGB", "acesFitted", "uExposureEV"})
        assert(source.find(displayTransform) == std::string::npos);

    // Lighting helpers use pow/max/clamp for radiance and shadow math.
    // The entry point only clamps the separate depth preview.
    const auto entry = source.find("void main()");
    assert(entry != std::string::npos);
    const auto colorMath = hasDepthPreview ? source.substr(entry) : source;
    assert(CountOccurrences(colorMath, "pow(") == 0);
    assert(CountOccurrences(colorMath, "max(") == 0);
    assert(CountOccurrences(colorMath, "clamp(") == (hasDepthPreview ? 1u : 0u));
    if (hasDepthPreview)
        assert(colorMath.find("clamp(1.0 - depth, 0.0, 1.0)") != std::string::npos);
}

void CheckSingleDisplayConversion()
{
    const std::string presentation = HybridPresentationShaders::PresentationFragment;
    assert(CountOccurrences(presentation, "vec3 linearToSRGB(") == 1);
    assert(CountOccurrences(presentation, "linearToSRGB(mapped)") == 1);
    const auto conversion = presentation.substr(presentation.find("vec3 linearToSRGB("),
        presentation.find("vec3 acesFitted(") - presentation.find("vec3 linearToSRGB("));
    assert(CountOccurrences(conversion, "max(") == 1);
    assert(CountOccurrences(conversion, "clamp(") == 0);
    const auto aces = presentation.substr(presentation.find("vec3 acesFitted("),
        presentation.find("// UE ACESCommon") - presentation.find("vec3 acesFitted("));
    assert(CountOccurrences(aces, "max(") == 0);
    assert(CountOccurrences(aces, "clamp(") == 1);
    assert(presentation.find("uSaturation != 1.0") != std::string::npos);
    assert(presentation.find("uContrast != 1.0") != std::string::npos);
    assert(presentation.find("pos *= uVignetteIntensity") < presentation.find("srgbLinearToAP1(exposed)"));
    assert(presentation.find("srgbLinearToAP1(exposed)") < presentation.find("mapped = acesFitted(exposed)"));
    assert(presentation.find("max(vec3(0.0), ap1ToSrgbLinear(ap1))") != std::string::npos);
    assert(presentation.find(
        "vec3 linearColor = texture(uHDRInput, vUV).rgb;") != std::string::npos);
}
} // namespace

int main()
{
    CheckInternalRenderSize();
    CheckOpticalWeightsRemainEnergyBounded();
    CheckACESMonotonicity();
    CheckSceneLinearFragment(SharedLightingShaderSource::BuildRasterLightingFragmentShader(), true);
    CheckSceneLinearFragment(RasterLightingShaders::ReflectionFragment, false);
    CheckSceneLinearFragment(ReadShader("Shaders/Vulkan/RasterLighting.frag.glsl"), true);
    CheckSceneLinearFragment(ReadShader("Shaders/Vulkan/Reflection.frag.glsl"), false);
    CheckSingleDisplayConversion();
    std::cout << "HybridPresentationContractTest passed\n";
    return 0;
}
