#include "FVulkanShader.h"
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
    std::cout << "Vulkan shader reflection: 2 permutations and missing-file diagnostic PASS\n";
}
