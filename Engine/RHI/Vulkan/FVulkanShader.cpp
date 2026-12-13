#include "FVulkanShader.h"
#include "../RHIResources.h"
#include "../../../ThirdParty/SPIRV-Reflect/spirv_reflect.h"
#include <algorithm>
#include <fstream>
#include <filesystem>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {
struct FShaderStages { bool geometry = false, fragment = true, tessellated = false; };
FShaderStages ShaderStages(const std::string& name) {
    // These descriptions mirror the Vulkan shader manifest.  The default is
    // the manifest's default vertex+fragment layout, including test shaders.
    struct FDescription { const char* name; FShaderStages stages; };
    static const FDescription descriptions[] = {
        {"TestCube", {false, true}},
        {"ReflectionProbe", {false, true}},
        {"TessDepth", {false, false, true}},
        {"Translucency", {true, true}},
        {"TessTranslucency", {true, true, true}},
        {"TessRaster", {true, true, true}},
        {"TessForward", {true, true, true}},
        {"HardwareDepth", {false, false}},
        {"HardwareRaster", {true, true}},
        {"HardwareForward", {true, true}},
        {"PointShadow", {false, false}},
    };
    for (const auto& description : descriptions)
        if (name == description.name) return description.stages;
    return {};
}
bool ReadShader(const std::filesystem::path& path, std::vector<uint32_t>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto size = in.tellg();
    if (size <= 0 || size % 4 != 0) return false;
    out.resize(static_cast<size_t>(size) / 4); in.seekg(0);
    return static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), size));
}
int ParameterType(const SpvReflectBlockVariable& member) {
    int parameterType = -1;
    const auto flags = member.type_description ? member.type_description->type_flags : 0;
    const auto& numeric = member.numeric;
    const bool scalar32 = numeric.scalar.width == 32;
    if (scalar32 && (flags & SPV_REFLECT_TYPE_FLAG_FLOAT)) {
        if (flags & SPV_REFLECT_TYPE_FLAG_MATRIX) {
            if (numeric.matrix.column_count == 3 && numeric.matrix.row_count == 3) parameterType = static_cast<int>(EShaderParameterType::Mat3);
            if (numeric.matrix.column_count == 4 && numeric.matrix.row_count == 4) parameterType = static_cast<int>(EShaderParameterType::Mat4);
        } else if (member.array.dims_count == 1 && numeric.vector.component_count == 3) parameterType = static_cast<int>(EShaderParameterType::Vec3Array);
        else if (!member.array.dims_count) {
            if (numeric.vector.component_count == 2) parameterType = static_cast<int>(EShaderParameterType::Vec2);
            else if (numeric.vector.component_count == 3) parameterType = static_cast<int>(EShaderParameterType::Vec3);
            else if (numeric.vector.component_count == 4) parameterType = static_cast<int>(EShaderParameterType::Vec4);
            else if (!(flags & SPV_REFLECT_TYPE_FLAG_VECTOR)) parameterType = static_cast<int>(EShaderParameterType::Float);
        }
    } else if (scalar32 && (flags & SPV_REFLECT_TYPE_FLAG_INT) && !(flags & (SPV_REFLECT_TYPE_FLAG_MATRIX | SPV_REFLECT_TYPE_FLAG_ARRAY))) {
        if ((flags & SPV_REFLECT_TYPE_FLAG_VECTOR) && numeric.vector.component_count==2 && numeric.scalar.signedness)
            parameterType = static_cast<int>(EShaderParameterType::IVec2);
        else if (!(flags & SPV_REFLECT_TYPE_FLAG_VECTOR))
            parameterType = static_cast<int>(numeric.scalar.signedness ? EShaderParameterType::Int : EShaderParameterType::UInt);
    }
    return parameterType;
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
    case SPV_REFLECT_SHADER_STAGE_TESSELLATION_CONTROL_BIT:
    case SPV_REFLECT_SHADER_STAGE_TESSELLATION_EVALUATION_BIT:
    case SPV_REFLECT_SHADER_STAGE_COMPUTE_BIT: expectedSet = 3; break;
    default: err = "unsupported SPIR-V shader stage"; ok = false; break;
    }
    for (uint32_t i = 0; i < module.descriptor_binding_count && ok; ++i) {
        const auto& b = module.descriptor_bindings[i];
        const std::string name = b.name && *b.name ? b.name : (b.type_description && b.type_description->type_name ? b.type_description->type_name : "");
        if (b.set != expectedSet) { err = "SPIR-V descriptor set does not match shader stage: " + name; ok = false; break; }
        auto existing = std::find_if(out.bindings.begin(), out.bindings.end(), [&](const auto& x) { return x.set == b.set && x.name == name; });
        if (existing == out.bindings.end()) out.bindings.push_back({name, b.set, b.binding, static_cast<uint32_t>(b.descriptor_type), b.count, b.block.padded_size, b.image.dim == SpvDimCube, b.image.arrayed != 0});
        else if (existing->binding != b.binding || existing->descriptorType != static_cast<uint32_t>(b.descriptor_type) || existing->count != b.count) {
            err = "inconsistent SPIR-V descriptor: " + name; ok = false;
        }
        for (uint32_t j = 0; b.descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_UNIFORM_BUFFER && j < b.block.member_count; ++j) {
            const auto& member = b.block.members[j];
            out.blockMembers.push_back({member.name ? member.name : "", b.set, b.binding,
                                        member.offset, member.size, member.array.stride,
                                        member.array.dims_count == 1 ? member.array.dims[0] : 0,
                                        member.numeric.matrix.stride, ParameterType(member)});
        }
    }
    for (uint32_t i = 0; i < module.push_constant_block_count && ok; ++i) {
        const auto& block = module.push_constant_blocks[i];
        out.pushConstantSize = (std::max)(out.pushConstantSize, (block.size + 3u) & ~3u);
        for (uint32_t j = 0; j < block.member_count; ++j) {
            const auto& member = block.members[j]; const std::string name = member.name ? member.name : "";
            auto existing = std::find_if(out.pushConstants.begin(), out.pushConstants.end(), [&](const auto& x) { return x.name == name; });
            if (existing == out.pushConstants.end()) out.pushConstants.push_back({name, 0, 0, member.offset, member.size,
                member.array.stride, member.array.dims_count == 1 ? member.array.dims[0] : 0,
                member.numeric.matrix.stride, ParameterType(member)});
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
    const auto stages = ShaderStages(name);
    auto readRequired = [&](const wchar_t* suffix, std::vector<uint32_t>& words) {
        const std::filesystem::path path(base.wstring() + suffix);
        if (ReadShader(path, words)) return true;
        err = "SPIR-V missing: " + path.u8string(); return false;
    };
    if (!readRequired(L".vert.spv", next.vertexWords) ||
        (stages.tessellated && (!readRequired(L".tesc.spv", next.tessControlWords) ||
                                !readRequired(L".tese.spv", next.tessEvaluationWords))) ||
        (stages.geometry && !readRequired(L".geom.spv", next.geometryWords)) ||
        (stages.fragment && !readRequired(L".frag.spv", next.fragmentWords))) return false;
    if (!Reflect(next.vertexWords, next.reflection, err) ||
        (stages.tessellated && (!Reflect(next.tessControlWords, next.reflection, err) ||
                                !Reflect(next.tessEvaluationWords, next.reflection, err))) ||
        (!next.geometryWords.empty() && !Reflect(next.geometryWords, next.reflection, err)) ||
        (!next.fragmentWords.empty() && !Reflect(next.fragmentWords, next.reflection, err))) return false;
    out = std::move(next); err.clear(); return true;
}
bool LoadVulkanComputeShader(const std::string& name, uint32_t permutation, FVulkanShaderModuleSet& out, std::string& err) {
    std::vector<wchar_t> exe(32768);
    const DWORD length=GetModuleFileNameW(nullptr,exe.data(),static_cast<DWORD>(exe.size()));
    if (!length || length >= exe.size()) { err="cannot determine executable path"; return false; }
    const auto path=std::filesystem::path(exe.data()).parent_path()/"Shaders"/(name+".p"+std::to_string(permutation)+".comp.spv");
    FVulkanShaderModuleSet next;
    if (!ReadShader(path,next.computeWords)) { err="SPIR-V missing: "+path.u8string(); return false; }
    if (!Reflect(next.computeWords,next.reflection,err)) return false;
    out=std::move(next); err.clear(); return true;
}
