#pragma once
#include "FShaderType.h"
#include <unordered_map>
struct FCompiledGlobalShader { FRHIGraphicsPipeline* pipeline = nullptr; FShaderParameterLayout layout; };
class FGlobalShaderMap {
public:
    bool Init(FRHIDevice& device, std::string& diagnostic);
    const FCompiledGlobalShader* Find(const FShaderType& type) const;
private:
    std::unordered_map<const FShaderType*,FCompiledGlobalShader> shaders_;
    std::uint64_t generation_=0;
};
template<class T> class TShaderRef {
public:
    explicit TShaderRef(const FGlobalShaderMap& map) : shader_(map.Find(T::StaticType())) {}
    explicit operator bool() const { return shader_ && shader_->pipeline; }
    FRHIGraphicsPipeline& Pipeline() const { return *shader_->pipeline; }
    const FShaderParameterLayout& Layout() const { return shader_->layout; }
private: const FCompiledGlobalShader* shader_;
};
