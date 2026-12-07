#include "FVulkanShader.h"
#include "../../../ThirdParty/SPIRV-Reflect/spirv_reflect.h"
#include <algorithm>
#include <fstream>
#include <filesystem>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {
bool ReadShader(const std::filesystem::path& path, std::vector<uint32_t>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto size = in.tellg();
    if (size <= 0 || size % 4 != 0) return false;
    out.resize(static_cast<size_t>(size) / 4); in.seekg(0);
    return static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), size));
}
bool Reflect(const std::vector<uint32_t>& words, FVulkanShaderReflection& out, std::string& err) {
    SpvReflectShaderModule module{};
    if (spvReflectCreateShaderModule(words.size()*4, words.data(), &module) != SPV_REFLECT_RESULT_SUCCESS) {
        err = "SPIR-V reflection failed"; return false;
    }
    bool ok = true;
    uint32_t expectedSet = UINT32_MAX;
    switch (module.shader_stage) {
    case SPV_REFLECT_SHADER_STAGE_VERTEX_BIT: expectedSet = 0; break;
    case SPV_REFLECT_SHADER_STAGE_FRAGMENT_BIT: expectedSet = 1; break;
    case SPV_REFLECT_SHADER_STAGE_GEOMETRY_BIT: expectedSet = 2; break;
    case SPV_REFLECT_SHADER_STAGE_COMPUTE_BIT: expectedSet = 3; break;
    default: err = "unsupported SPIR-V shader stage"; ok = false; break;
    }
    for (uint32_t i = 0; i < module.descriptor_binding_count && ok; ++i) {
        const auto& b = module.descriptor_bindings[i];
        const std::string name = b.name ? b.name : "";
        if (b.set != expectedSet) { err = "SPIR-V descriptor set does not match shader stage: " + name; ok = false; break; }
        auto existing = std::find_if(out.bindings.begin(), out.bindings.end(), [&](const auto& x) { return x.set == b.set && x.name == name; });
        if (existing == out.bindings.end()) out.bindings.push_back({name, b.set, b.binding, static_cast<uint32_t>(b.descriptor_type), b.count});
        else if (existing->binding != b.binding || existing->descriptorType != static_cast<uint32_t>(b.descriptor_type) || existing->count != b.count) {
            err = "inconsistent SPIR-V descriptor: " + name; ok = false;
        }
    }
    for (uint32_t i = 0; i < module.push_constant_block_count && ok; ++i) {
        const auto& block = module.push_constant_blocks[i];
        out.pushConstantSize = (std::max)(out.pushConstantSize, (block.size + 3u) & ~3u);
        for (uint32_t j = 0; j < block.member_count; ++j) {
            const auto& member = block.members[j]; const std::string name = member.name ? member.name : "";
            auto existing = std::find_if(out.pushConstants.begin(), out.pushConstants.end(), [&](const auto& x) { return x.name == name; });
            if (existing == out.pushConstants.end()) out.pushConstants.push_back({name, member.offset, member.size});
            else if (existing->offset != member.offset || existing->size != member.size) { err = "inconsistent push constant: " + name; ok = false; break; }
        }
    }
    spvReflectDestroyShaderModule(&module); return ok;
}
}
bool LoadVulkanShader(const std::string& name, uint32_t permutation, FVulkanShaderModuleSet& out, std::string& err) {
    FVulkanShaderModuleSet next;
    std::vector<wchar_t> exe(32768);
    const DWORD length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!length || length >= exe.size()) { err = "cannot determine executable path"; return false; }
    const auto base = std::filesystem::path(exe.data()).parent_path() / "Shaders" / (name + ".p" + std::to_string(permutation));
    if (!ReadShader(base.wstring() + L".vert.spv", next.vertexWords) || !ReadShader(base.wstring() + L".frag.spv", next.fragmentWords)) {
        err = "SPIR-V missing: " + base.u8string(); return false;
    }
    if (!Reflect(next.vertexWords, next.reflection, err) || !Reflect(next.fragmentWords, next.reflection, err)) return false;
    out = std::move(next); err.clear(); return true;
}
