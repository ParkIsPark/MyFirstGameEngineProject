#include "FGlobalShaderMap.h"
#include "../../RHI/Vulkan/FVulkanDevice.h"
#include "../../RHI/Vulkan/FVulkanShader.h"
#include <iostream>
#include <set>

namespace {
bool InjectPermutation(const char* source, const std::vector<const char*>& dimensions,
                       std::uint32_t id, std::string& result, std::string& diagnostic) {
    if (!source) return true;
    result = source;
    if (dimensions.empty()) return true;
    const auto end = result.find('\n');
    if (result.compare(0, 8, "#version") != 0 || end == std::string::npos) {
        diagnostic = "permutation shader must begin with a #version line";
        return false;
    }
    std::string defines;
    for (std::size_t bit = 0; bit < dimensions.size(); ++bit)
        defines += std::string("#define ") + dimensions[bit] + " " + ((id & (1u << bit)) ? "1\n" : "0\n");
    result.insert(end + 1, defines);
    return true;
}
}
bool FGlobalShaderMap::Init(FRHIDevice& device, std::string& diagnostic) {
    if (generation_==device.ContextGeneration() && !shaders_.empty()) return true;
    shaders_.clear(); generation_=0; EnsureBuiltinShaderTypes();
    for (const auto* type:RegisteredGlobalShaders()) {
        const auto dimensions = type->permutationDimensions();
        if (dimensions.size() >= 32) { diagnostic=std::string(type->name)+": too many permutation dimensions"; shaders_.clear(); return false; }
        const std::uint32_t count = 1u << dimensions.size();
        for (std::uint32_t id = 0; id < count; ++id) {
            if (!type->shouldCompilePermutation(id)) continue;
            FCompiledGlobalShader shader; auto desc=type->description(); desc.permutationId=id;
            if (dynamic_cast<FVulkanDevice*>(&device)) {
                FVulkanShaderModuleSet available;
                std::string unavailable;
                if (!desc.shaderName || !*desc.shaderName || !LoadVulkanShader(desc.shaderName, id, available, unavailable)) {
                    if (!unavailable.empty() && unavailable.find("SPIR-V missing:") != 0) { diagnostic=unavailable; shaders_.clear(); return false; }
                    static std::set<std::string> reported;
                    if (reported.insert(type->name).second) std::cerr << "[Vulkan] shader unavailable: " << type->name << '\n';
                    continue;
                }
            }
            std::string vertex, geometry, fragment;
            if (!InjectPermutation(desc.vertexSource,dimensions,id,vertex,diagnostic) ||
                !InjectPermutation(desc.geometrySource,dimensions,id,geometry,diagnostic) ||
                !InjectPermutation(desc.fragmentSource,dimensions,id,fragment,diagnostic)) { shaders_.clear(); return false; }
            if (desc.vertexSource) desc.vertexSource=vertex.c_str();
            if (desc.geometrySource) desc.geometrySource=geometry.c_str();
            if (desc.fragmentSource) desc.fragmentSource=fragment.c_str();
            shader.pipeline=device.GetOrCreatePipeline(desc,diagnostic);
            if (!shader.pipeline || !device.BuildShaderParameterLayout(*shader.pipeline,type->permutationFields(id),shader.layout,diagnostic)) { diagnostic=std::string(type->name)+"["+std::to_string(id)+"]: "+diagnostic; shaders_.clear(); return false; }
            shaders_.emplace(std::make_pair(type,id),std::move(shader));
        }
    }
    generation_=device.ContextGeneration(); diagnostic.clear(); return true;
}
const FCompiledGlobalShader* FGlobalShaderMap::Find(const FShaderType& type, std::uint32_t id) const {
    const auto it=shaders_.find(std::make_pair(&type,id)); return it==shaders_.end() ? nullptr : &it->second;
}
