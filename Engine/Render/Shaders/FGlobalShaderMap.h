#pragma once
#include "FShaderType.h"
#include <map>
struct FCompiledGlobalShader { FRHIGraphicsPipeline* pipeline = nullptr; FShaderParameterLayout layout; };
class FGlobalShaderMap {
public:
    bool Init(FRHIDevice& device, std::string& diagnostic);
    const FCompiledGlobalShader* Find(const FShaderType& type, std::uint32_t permutationId = 0) const;
private:
    std::map<std::pair<const FShaderType*,std::uint32_t>,FCompiledGlobalShader> shaders_;
    std::uint64_t generation_=0;
};
template<class T> class TShaderRef {
public:
    explicit TShaderRef(const FGlobalShaderMap& map, std::uint32_t permutationId = 0) : shader_(map.Find(T::StaticType(), permutationId)) {}
    explicit operator bool() const { return shader_ && shader_->pipeline; }
    FRHIGraphicsPipeline& Pipeline() const { return *shader_->pipeline; }
    const FShaderParameterLayout& Layout() const { return shader_->layout; }
private: const FCompiledGlobalShader* shader_;
};
