#pragma once
#include "RHIResources.h"
#include <glm/glm.hpp>
#include <string>

class FRHICommandList
{
public:
    virtual ~FRHICommandList() = default;
    virtual void BeginRenderPass(const FRHIRenderPassDesc&) = 0;
    virtual void EndRenderPass() = 0;
    virtual void SetPipeline(FRHIGraphicsPipeline&) = 0;
    virtual void SetVertexInput(const FRHIBuffer&, const FRHIVertexLayout&, const FRHIBuffer*) = 0;
    virtual void SetTexture(unsigned, const FRHITexture&) = 0;
    virtual void SetUniform(int, int) = 0;
    virtual void SetUniform(int, unsigned) = 0;
    virtual void SetUniform(int, float) = 0;
    virtual void SetUniform(int, const glm::vec2&) = 0;
    virtual void SetUniform(int, const glm::vec3&) = 0;
    virtual void SetUniform(int, const glm::vec4&) = 0;
    virtual void SetUniform(int, const glm::mat3&) = 0;
    virtual void SetUniform(int, const glm::mat4&) = 0;
    virtual void SetUniformArray(int, const glm::vec3*, std::uint32_t) = 0;
    virtual void DrawIndexed(std::uint32_t, std::uint32_t) = 0;
    virtual void Draw(std::uint32_t) = 0;
    virtual bool CheckError(const char*, std::string&) = 0;
};
