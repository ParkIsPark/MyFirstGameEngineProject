#include "FGlobalShaderMap.h"
#include "../../RHI/Vulkan/FVulkanDevice.h"
#include "../../RHI/Vulkan/FVulkanShader.h"
#include "RenderingThread.h"
#include <cassert>
#include <iostream>
#include <mutex>
#include <set>

namespace {
std::set<const FShaderType*>& LazyTypes() { static std::set<const FShaderType*> types; return types; }
std::set<std::string>& LazyComputeNames() { static std::set<std::string> names; return names; }
std::mutex& LazyRegistryMutex() { static std::mutex mutex; return mutex; }
bool IsLazyType(const FShaderType* type) {
    std::lock_guard<std::mutex> lock(LazyRegistryMutex()); return LazyTypes().count(type)!=0;
}
bool IsLazyCompute(const char* name) {
    std::lock_guard<std::mutex> lock(LazyRegistryMutex()); return name && LazyComputeNames().count(name)!=0;
}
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
void RegisterLazyGlobalShader(const FShaderType* type) {
    std::lock_guard<std::mutex> lock(LazyRegistryMutex()); LazyTypes().insert(type);
}
void RegisterLazyComputeShader(const char* name) {
    std::lock_guard<std::mutex> lock(LazyRegistryMutex()); if(name && *name) LazyComputeNames().insert(name);
}

bool FGlobalShaderMap::Compile(const FShaderType& type, std::uint32_t id, std::string& diagnostic) {
    assert(IsInRenderingThread());
    const auto dimensions=type.permutationDimensions();
    if(dimensions.size()>=32 || id >= (1u << dimensions.size()) || !type.shouldCompilePermutation(id)) {
        diagnostic=std::string(type.name)+": invalid shader permutation"; return false;
    }
    FCompiledGlobalShader shader; auto desc=type.description(); desc.permutationId=id;
    type.configurePermutation(id,desc);
    if(dynamic_cast<FVulkanDevice*>(device_)) {
        FVulkanShaderModuleSet available;
        if(!desc.shaderName || !*desc.shaderName || !LoadVulkanShader(desc.shaderName,id,available,diagnostic)) {
            if(diagnostic.empty()) diagnostic=std::string(type.name)+": Vulkan shader name unavailable";
            return false;
        }
    }
    std::string vertex,geometry,fragment;
    if(!InjectPermutation(desc.vertexSource,dimensions,id,vertex,diagnostic) ||
       !InjectPermutation(desc.geometrySource,dimensions,id,geometry,diagnostic) ||
       !InjectPermutation(desc.fragmentSource,dimensions,id,fragment,diagnostic)) return false;
    if(desc.vertexSource) desc.vertexSource=vertex.c_str();
    if(desc.geometrySource) desc.geometrySource=geometry.c_str();
    if(desc.fragmentSource) desc.fragmentSource=fragment.c_str();
    shader.pipeline=device_->GetOrCreatePipeline(desc,diagnostic);
    if(!shader.pipeline || !device_->BuildShaderParameterLayout(*shader.pipeline,type.permutationFields(id),shader.layout,diagnostic)) {
        diagnostic=std::string(type.name)+"["+std::to_string(id)+"]: "+diagnostic; return false;
    }
    shaders_.emplace(std::make_pair(&type,id),std::move(shader));
    diagnostic.clear(); return true;
}

bool FGlobalShaderMap::Init(FRHIDevice& device, std::string& diagnostic) {
    assert(IsInRenderingThread());
    if (device_==&device && generation_==device.ContextGeneration() && !shaders_.empty()) return true;
    shaders_.clear(); computeShaders_.clear(); generation_=0; device_=&device; EnsureBuiltinShaderTypes();
    for (const auto* type:RegisteredGlobalShaders()) {
        if(IsLazyType(type)) continue;
        const auto dimensions = type->permutationDimensions();
        if (dimensions.size() >= 32) { diagnostic=std::string(type->name)+": too many permutation dimensions"; shaders_.clear(); return false; }
        const std::uint32_t count = 1u << dimensions.size();
        for (std::uint32_t id = 0; id < count; ++id) {
            if (!type->shouldCompilePermutation(id)) continue;
            // The deprecated GL source only supports the Phong permutations.
            if (type == &FLightingShader::StaticType() && (id & TShaderPermutationDomain<FLightingShader>::Pbr) &&
                !dynamic_cast<FVulkanDevice*>(&device)) continue;
            if(!Compile(*type,id,diagnostic)) {
                if(dynamic_cast<FVulkanDevice*>(&device) && diagnostic.find("SPIR-V missing:")==0) {
                    static std::set<std::string> reported;
                    if(reported.insert(type->name).second) std::cerr << "[Vulkan] shader unavailable: " << type->name << '\n';
                    continue;
                }
                shaders_.clear(); return false;
            }
        }
    }
    generation_=device.ContextGeneration(); diagnostic.clear(); return true;
}
bool FGlobalShaderMap::IsCompiled(const FShaderType& type,std::uint32_t id) const {
    assert(IsInRenderingThread());
    return shaders_.find(std::make_pair(&type,id))!=shaders_.end();
}
bool FGlobalShaderMap::IsComputeCompiled(const char* name,std::uint32_t id) const {
    assert(IsInRenderingThread());
    return name && computeShaders_.find(std::make_pair(std::string(name),id))!=computeShaders_.end();
}
FRHIShader* FGlobalShaderMap::FindCompute(const char* name,std::uint32_t id,std::string& diagnostic) {
    assert(IsInRenderingThread());
    if(!IsLazyCompute(name)) {diagnostic="compute shader is not registered for lazy creation"; return nullptr;}
    if(!device_ || generation_!=device_->ContextGeneration()) {diagnostic="shader map is not initialized"; return nullptr;}
    const auto key=std::make_pair(std::string(name),id);
    const auto it=computeShaders_.find(key);
    if(it!=computeShaders_.end()) {diagnostic.clear(); return it->second;}
    auto* shader=device_->GetOrCreateComputeShader(name,id,diagnostic);
    if(!shader) return nullptr;
    computeShaders_.emplace(key,shader); diagnostic.clear(); return shader;
}
const FCompiledGlobalShader* FGlobalShaderMap::Find(const FShaderType& type, std::uint32_t id, std::string* diagnostic) {
    assert(IsInRenderingThread());
    auto it=shaders_.find(std::make_pair(&type,id));
    if(it==shaders_.end() && IsLazyType(&type) && device_ && generation_==device_->ContextGeneration()) {
        std::string error;
        if(!Compile(type,id,error)) {
            if(diagnostic) *diagnostic=error; return nullptr;
        }
        it=shaders_.find(std::make_pair(&type,id));
    }
    if(it==shaders_.end()) {if(diagnostic) *diagnostic=std::string(type.name)+": shader unavailable"; return nullptr;}
    if(diagnostic) diagnostic->clear(); return &it->second;
}
