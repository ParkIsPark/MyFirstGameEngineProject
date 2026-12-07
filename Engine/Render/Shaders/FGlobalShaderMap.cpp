#include "FGlobalShaderMap.h"
bool FGlobalShaderMap::Init(FRHIDevice& device, std::string& diagnostic) {
    if (generation_==device.ContextGeneration() && !shaders_.empty()) return true;
    shaders_.clear(); generation_=0; EnsureBuiltinShaderTypes();
    for (const auto* type:RegisteredGlobalShaders()) {
        FCompiledGlobalShader shader; auto desc=type->description(); shader.pipeline=device.GetOrCreatePipeline(desc,diagnostic);
        if (!shader.pipeline || !device.BuildShaderParameterLayout(*shader.pipeline,type->fields(),shader.layout,diagnostic)) { diagnostic=std::string(type->name)+": "+diagnostic; shaders_.clear(); return false; }
        shaders_.emplace(type,std::move(shader));
    }
    generation_=device.ContextGeneration(); diagnostic.clear(); return true;
}
const FCompiledGlobalShader* FGlobalShaderMap::Find(const FShaderType& type) const { auto it=shaders_.find(&type); return it==shaders_.end() ? nullptr : &it->second; }
