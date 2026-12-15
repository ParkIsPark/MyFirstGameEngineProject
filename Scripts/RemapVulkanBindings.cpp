#include "spirv_reflect.h"
#include <cstdint>
#include <cstring>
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
    const bool verify=argc>1 && std::string(argv[1])=="--verify";
    const int firstArgument=verify?2:1;
    if (argc <= firstArgument) { std::cerr << "usage: RemapVulkanBindings [--verify] stage.spv [...]\n"; return 2; }
    for (int i = firstArgument; i < argc; ++i) {
        std::vector<uint32_t> words; SpvReflectShaderModule module{};
        if (!Read(argv[i], words) || spvReflectCreateShaderModule(words.size()*4, words.data(), &module) != SPV_REFLECT_RESULT_SUCCESS) {
            std::cerr << "cannot reflect " << argv[i] << '\n'; return 1;
        }
        uint32_t set = UINT32_MAX;
        // Use the fourth set for tessellation too, within Vulkan's minimum
        // maxBoundDescriptorSets. TCS gets even bindings, TES gets odd ones.
        uint32_t stride = 1, first = 0;
        switch (module.shader_stage) {
        case SPV_REFLECT_SHADER_STAGE_VERTEX_BIT: set = 0; break;
        case SPV_REFLECT_SHADER_STAGE_FRAGMENT_BIT: set = 1; break;
        case SPV_REFLECT_SHADER_STAGE_GEOMETRY_BIT: set = 2; break;
        case SPV_REFLECT_SHADER_STAGE_TESSELLATION_CONTROL_BIT: set = 3; stride = 2; break;
        case SPV_REFLECT_SHADER_STAGE_TESSELLATION_EVALUATION_BIT: set = 3; stride = 2; first = 1; break;
        case SPV_REFLECT_SHADER_STAGE_COMPUTE_BIT: set = 3; break;
        default: std::cerr << "unsupported shader stage\n"; spvReflectDestroyShaderModule(&module); return 1;
        }
        if(verify) {
            const std::string path(argv[i]);
            const auto suffix = [&path](const char* value) { const size_t n=std::strlen(value); return path.size()>=n && path.compare(path.size()-n,n,value)==0; };
            const bool stageMatches =
                (suffix(".vert.spv") && module.shader_stage==SPV_REFLECT_SHADER_STAGE_VERTEX_BIT) ||
                (suffix(".frag.spv") && module.shader_stage==SPV_REFLECT_SHADER_STAGE_FRAGMENT_BIT) ||
                (suffix(".geom.spv") && module.shader_stage==SPV_REFLECT_SHADER_STAGE_GEOMETRY_BIT) ||
                (suffix(".tesc.spv") && module.shader_stage==SPV_REFLECT_SHADER_STAGE_TESSELLATION_CONTROL_BIT) ||
                (suffix(".tese.spv") && module.shader_stage==SPV_REFLECT_SHADER_STAGE_TESSELLATION_EVALUATION_BIT) ||
                (suffix(".comp.spv") && module.shader_stage==SPV_REFLECT_SHADER_STAGE_COMPUTE_BIT);
            bool ok=stageMatches && module.entry_point_name && std::strcmp(module.entry_point_name,"main")==0 && module.entry_point_count==1;
            for(uint32_t j=0;j<module.descriptor_binding_count;++j)
                if(module.descriptor_bindings[j].set!=set || module.descriptor_bindings[j].binding!=first+j*stride) ok=false;
            spvReflectDestroyShaderModule(&module);
            if(!ok) { std::cerr << "invalid shader stage, entry point or descriptor layout: " << argv[i] << '\n'; return 1; }
            continue;
        }
        bool ok = true;
        for (uint32_t j = 0; j < module.descriptor_binding_count; ++j) {
            auto& binding = module.descriptor_bindings[j];
            const char* name = binding.name && *binding.name ? binding.name :
                (binding.type_description ? binding.type_description->type_name : nullptr);
            if (!name || !*name) { std::cerr << "unnamed descriptor in " << argv[i] << '\n'; ok = false; break; }
            std::cout << argv[i] << " set=" << set << " name=" << name << " binding=" << first + j * stride << '\n';
            if (spvReflectChangeDescriptorBindingNumbers(&module, &binding, first + j * stride, set) != SPV_REFLECT_RESULT_SUCCESS) { ok = false; break; }
        }
        SpvReflectShaderModule verified{};
        if (ok && spvReflectCreateShaderModule(spvReflectGetCodeSize(&module), spvReflectGetCode(&module), &verified) == SPV_REFLECT_RESULT_SUCCESS) {
            for (uint32_t j = 0; j < verified.descriptor_binding_count; ++j)
                if (verified.descriptor_bindings[j].set != set || verified.descriptor_bindings[j].binding != first + j * stride) ok = false;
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
