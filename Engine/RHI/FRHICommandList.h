#pragma once
#include "RHIResources.h"
#include <glm/glm.hpp>
#include <string>

class FRHICommandList
{
public:
    virtual ~FRHICommandList() = default;
    virtual void Transition(FRHITexture&, ERHIAccess before, ERHIAccess after) = 0;
    virtual bool Transition(FRHIBuffer&, ERHIAccess, ERHIAccess) { return RejectCompute(); }
    virtual bool SetComputeShader(FRHIShader&) { return RejectCompute(); }
    virtual bool SetStorageBuffer(const char*, FRHIBuffer&) { return RejectCompute(); }
    virtual bool SetStorageImage(const char*, FRHITexture&, std::uint32_t = 0) { return RejectCompute(); }
    virtual bool Dispatch(std::uint32_t, std::uint32_t, std::uint32_t) { return RejectCompute(); }
    const std::string& ComputeDiagnostic() const { return computeDiagnostic_; }
    virtual void BeginRenderPass(const FRHIRenderPassDesc&) = 0;
    virtual void EndRenderPass() = 0;
    virtual void SetPipeline(FRHIGraphicsPipeline&) = 0;
    virtual void SetCullMode(ERHICullMode) = 0;
    virtual void SetVertexInput(const FRHIBuffer&, const FRHIVertexLayout&, const FRHIBuffer*) = 0;
    virtual void SetInstanceInput(FRHIBuffer&, const FRHIVertexLayout&, std::uint32_t firstInstanceByteOffset) = 0;
    virtual void SetTexture(unsigned, const FRHITexture&) = 0;
    virtual void SetTextureMinFilter(unsigned unit, const FRHITexture& texture, ERHITextureFilter) {
        SetTexture(unit, texture);
    }
    virtual void SetUniform(int, int) = 0;
    virtual void SetUniform(int, unsigned) = 0;
    virtual void SetUniform(int, float) = 0;
    virtual void SetUniform(int, const glm::vec2&) = 0;
    virtual void SetUniform(int, const glm::ivec2&) { RejectCompute(); }
    virtual void SetUniform(int, const glm::vec3&) = 0;
    virtual void SetUniform(int, const glm::vec4&) = 0;
    virtual void SetUniform(int, const glm::mat3&) = 0;
    virtual void SetUniform(int, const glm::mat4&) = 0;
    virtual void SetUniformArray(int, const glm::vec3*, std::uint32_t) = 0;
    virtual void SetParameters(const FRHIGraphicsPipeline&, const void* params, const FShaderParameterLayout& layout) {
        const auto* bytes=static_cast<const unsigned char*>(params);
        for (const auto& b:layout.bindings) {
            const auto* p=bytes+b.offset;
            switch(b.type) {
            case EShaderParameterType::Texture: { auto* texture=*reinterpret_cast<FRHITexture* const*>(p); if(texture) SetTexture(b.textureUnit,*texture); break; }
            case EShaderParameterType::Int: SetUniform(b.location,*reinterpret_cast<const int*>(p)); break;
            case EShaderParameterType::UInt: SetUniform(b.location,*reinterpret_cast<const unsigned*>(p)); break;
            case EShaderParameterType::Float: SetUniform(b.location,*reinterpret_cast<const float*>(p)); break;
            case EShaderParameterType::Vec2: SetUniform(b.location,*reinterpret_cast<const glm::vec2*>(p)); break;
            case EShaderParameterType::IVec2: SetUniform(b.location,*reinterpret_cast<const glm::ivec2*>(p)); break;
            case EShaderParameterType::Vec3: SetUniform(b.location,*reinterpret_cast<const glm::vec3*>(p)); break;
            case EShaderParameterType::Vec4: SetUniform(b.location,*reinterpret_cast<const glm::vec4*>(p)); break;
            case EShaderParameterType::Mat3: SetUniform(b.location,*reinterpret_cast<const glm::mat3*>(p)); break;
            case EShaderParameterType::Mat4: SetUniform(b.location,*reinterpret_cast<const glm::mat4*>(p)); break;
            case EShaderParameterType::Vec3Array: SetUniformArray(b.location,reinterpret_cast<const glm::vec3*>(p),b.count); break;
            }
        }
    }
    virtual void DrawIndexed(std::uint32_t, std::uint32_t) = 0;
    virtual void DrawIndexedInstanced(std::uint32_t indexCount, std::uint32_t firstIndex, std::uint32_t instanceCount) = 0;
    virtual void Draw(std::uint32_t) = 0;
    virtual bool CheckError(const char*, std::string&) = 0;
private:
    bool RejectCompute() { computeDiagnostic_ = "Compute commands are unavailable on this RHI command list"; return false; }
    std::string computeDiagnostic_;
};
