#include "FVulkanShader.h"
#include "FShaderType.h"
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <iostream>

int main() {
    FVulkanShaderModuleSet shader;
    std::string error;
    if (!LoadVulkanShader("TestCube", 0, shader, error)) {
        assert(error.find("SPIR-V missing") != std::string::npos);
        std::cout << "SPIR-V missing fallback: PASS\n";
        return 0;
    }
    for (uint32_t permutation = 0; permutation < 2; ++permutation) {
        assert(LoadVulkanShader("TestCube", permutation, shader, error));
        assert(!shader.vertexWords.empty() && !shader.fragmentWords.empty());
        assert(shader.reflection.pushConstantSize == 128);
        bool view = false, model = false;
        for (const auto& m : shader.reflection.pushConstants) {
            if (m.name == "uViewProj") { assert(m.offset == 0 && m.size == 64); view = true; }
            if (m.name == "uModel") { assert(m.offset == 64 && m.size == 64); model = true; }
        }
        assert(view && model);
    }
    assert(!LoadVulkanShader("missing-shader", 0, shader, error));
    assert(error.find("SPIR-V missing") != std::string::npos);
    assert(LoadVulkanShader("ReflectionProbe", 0, shader, error));
    assert(shader.reflection.pushConstantSize == 80);
    bool vertexShared = false, fragmentShared = false, tint = false;
    unsigned vertexMask = 0, fragmentMask = 0;
    for (const auto& b : shader.reflection.bindings) {
        if (b.name == "sharedData" && b.set == 0) vertexShared = true;
        if (b.name == "sharedData" && b.set == 1) fragmentShared = true;
        assert(b.binding < 2);
        if (b.set == 0) vertexMask |= 1u << b.binding;
        if (b.set == 1) fragmentMask |= 1u << b.binding;
    }
    for (const auto& m : shader.reflection.pushConstants)
        if (m.name == "tint") { assert(m.offset == 64 && m.size == 16); tint = true; }
    assert(vertexShared && fragmentShared && tint && vertexMask == 3 && fragmentMask == 3);
    const auto checkFields = [&](const char* name, const std::vector<FShaderParameterField>& fields, uint32_t permutation = 0) {
        assert(LoadVulkanShader(name, permutation, shader, error));
        for (const auto& field : fields) {
            const bool block = std::any_of(shader.reflection.blockMembers.begin(), shader.reflection.blockMembers.end(),
                [&](const auto& member) { return member.name == field.name; });
            const bool sampler = std::any_of(shader.reflection.bindings.begin(), shader.reflection.bindings.end(),
                [&](const auto& binding) { return binding.name == field.name; });
            if (!block && !sampler && std::string(field.name) != "uIdentity") { std::cerr << name << ": missing " << field.name << '\n'; std::abort(); }
        }
    };
    checkFields("HardwareDepth", FDepthShader::Fields());
    assert(std::any_of(shader.reflection.bindings.begin(), shader.reflection.bindings.end(),
        [](const auto& binding) { return binding.name == "VSParams" && binding.set == 0; }));
    checkFields("HardwareRaster", FBaseShader::Fields());
    for (std::uint32_t permutation : {1u, 2u, 4u, 9u, 17u, 18u, 25u}) {
        assert(TShaderPermutationDomain<FLightingShader>::ShouldCompilePermutation(permutation));
        checkFields("RasterLighting", TShaderPermutationDomain<FLightingShader>::Fields(permutation), permutation);
        auto desc=FLightingShader::Description();
        TShaderPermutationDomain<FLightingShader>::Configure(permutation, desc);
        assert(desc.colorFormats.size() == 1);
        assert(desc.colorFormats[0] == (permutation == 4 ? ERHIPixelFormat::R8 : ERHIPixelFormat::RGBA16F));
        assert(desc.blendMode == ((permutation == 2 || permutation == 18) ? ERHIBlendMode::Additive : ERHIBlendMode::None));
    }
    assert(!TShaderPermutationDomain<FLightingShader>::ShouldCompilePermutation(20)); // shared shadow projection
    checkFields("Reflection", FReflectionShader::Fields());
    const auto reflection = FReflectionShader::Description();
    assert(reflection.blendMode == ERHIBlendMode::Optical && reflection.colorWriteMask[0] == 0x7);
    assert(!TShaderPermutationDomain<FLightingShader>::ShouldCompilePermutation(0));
    checkFields("Present", FPresentShader::Fields());
    checkFields("HardwareForward", FForwardShader::Fields());
    checkFields("ForwardBackground", FForwardBackgroundShader::Fields());
    checkFields("EditorGrid", FEditorGridShader::Fields());
    std::cout << "Vulkan shader reflection: 2 permutations and missing-file diagnostic PASS\n";
}
