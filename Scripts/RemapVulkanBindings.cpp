#include "spirv_reflect.h"
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

static bool Read(const char* path, std::vector<uint32_t>& words) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    auto size = in.tellg(); if (size <= 0 || size % 4 != 0) return false;
    words.resize(static_cast<size_t>(size) / 4); in.seekg(0);
    return static_cast<bool>(in.read(reinterpret_cast<char*>(words.data()), size));
}
int main(int argc, char** argv) {
    if (argc < 2) { std::cerr << "usage: RemapVulkanBindings stage.spv [...]\n"; return 2; }
    for (int i = 1; i < argc; ++i) {
        std::vector<uint32_t> words; SpvReflectShaderModule module{};
        if (!Read(argv[i], words) || spvReflectCreateShaderModule(words.size()*4, words.data(), &module) != SPV_REFLECT_RESULT_SUCCESS) {
            std::cerr << "cannot reflect " << argv[i] << '\n'; return 1;
        }
        uint32_t set = UINT32_MAX;
        switch (module.shader_stage) {
        case SPV_REFLECT_SHADER_STAGE_VERTEX_BIT: set = 0; break;
        case SPV_REFLECT_SHADER_STAGE_FRAGMENT_BIT: set = 1; break;
        case SPV_REFLECT_SHADER_STAGE_GEOMETRY_BIT: set = 2; break;
        case SPV_REFLECT_SHADER_STAGE_COMPUTE_BIT: set = 3; break;
        default: std::cerr << "unsupported shader stage\n"; spvReflectDestroyShaderModule(&module); return 1;
        }
        bool ok = true;
        for (uint32_t j = 0; j < module.descriptor_binding_count; ++j) {
            auto& binding = module.descriptor_bindings[j];
            const char* name = binding.name && *binding.name ? binding.name :
                (binding.type_description ? binding.type_description->type_name : nullptr);
            if (!name || !*name) { std::cerr << "unnamed descriptor in " << argv[i] << '\n'; ok = false; break; }
            std::cout << argv[i] << " set=" << set << " name=" << name << " binding=" << j << '\n';
            if (spvReflectChangeDescriptorBindingNumbers(&module, &binding, j, set) != SPV_REFLECT_RESULT_SUCCESS) { ok = false; break; }
        }
        SpvReflectShaderModule verified{};
        if (ok && spvReflectCreateShaderModule(spvReflectGetCodeSize(&module), spvReflectGetCode(&module), &verified) == SPV_REFLECT_RESULT_SUCCESS) {
            for (uint32_t j = 0; j < verified.descriptor_binding_count; ++j)
                if (verified.descriptor_bindings[j].set != set || verified.descriptor_bindings[j].binding != j) ok = false;
            spvReflectDestroyShaderModule(&verified);
        } else ok = false;
        if (ok) {
            std::ofstream out(argv[i], std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(spvReflectGetCode(&module)), spvReflectGetCodeSize(&module));
            ok = static_cast<bool>(out);
        }
        spvReflectDestroyShaderModule(&module);
        if (!ok) { std::cerr << "cannot remap " << argv[i] << '\n'; return 1; }
    }
    return 0;
}
