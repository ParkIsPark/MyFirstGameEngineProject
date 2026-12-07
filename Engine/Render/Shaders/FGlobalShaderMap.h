#pragma once
#include "FShaderType.h"
#include <map>
void RegisterLazyGlobalShader(const FShaderType* type);
void RegisterLazyComputeShader(const char* name);
struct FCompiledGlobalShader { FRHIGraphicsPipeline* pipeline = nullptr; FShaderParameterLayout layout; };
class FGlobalShaderMap {
public:
    bool Init(FRHIDevice& device, std::string& diagnostic);
    const FCompiledGlobalShader* Find(const FShaderType& type, std::uint32_t permutationId = 0, std::string* diagnostic = nullptr) const;
    bool IsCompiled(const FShaderType& type, std::uint32_t permutationId = 0) const;
    FRHIShader* FindCompute(const char* name, std::uint32_t permutationId, std::string& diagnostic);
    bool IsComputeCompiled(const char* name, std::uint32_t permutationId = 0) const;
private:
    bool Compile(const FShaderType& type, std::uint32_t permutationId, std::string& diagnostic);
    FRHIDevice* device_ = nullptr;
    std::map<std::pair<std::string,std::uint32_t>,FRHIShader*> computeShaders_;
    std::map<std::pair<const FShaderType*,std::uint32_t>,FCompiledGlobalShader> shaders_;
    std::uint64_t generation_=0;
};
template<class T> class TShaderRef {
public:
    explicit TShaderRef(const FGlobalShaderMap& map, std::uint32_t permutationId = 0, std::string* diagnostic = nullptr) : shader_(map.Find(T::StaticType(), permutationId, diagnostic)) {}
    explicit operator bool() const { return shader_ && shader_->pipeline; }
    FRHIGraphicsPipeline& Pipeline() const { return *shader_->pipeline; }
    const FShaderParameterLayout& Layout() const { return shader_->layout; }
private: const FCompiledGlobalShader* shader_;
};
