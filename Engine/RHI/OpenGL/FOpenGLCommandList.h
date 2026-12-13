#pragma once
#include "FRHICommandList.h"
#include "FOpenGLStateScope.h"
#include <cstdint>

class FOpenGLFramebufferCache;
class FOpenGLCommandList final : public FRHICommandList
{
public:
    explicit FOpenGLCommandList(std::uint64_t generation);
    FOpenGLCommandList(std::uint64_t generation, std::shared_ptr<FOpenGLFramebufferCache> cache);
    ~FOpenGLCommandList() override;
    void Transition(FRHITexture&, ERHIAccess, ERHIAccess) override {}
    void BeginRenderPass(const FRHIRenderPassDesc&) override;
    void EndRenderPass() override;
    void SetPipeline(FRHIGraphicsPipeline&) override;
    void SetCullMode(ERHICullMode) override;
    void SetVertexInput(const FRHIBuffer&, const FRHIVertexLayout&, const FRHIBuffer*) override;
    void SetInstanceInput(FRHIBuffer&, const FRHIVertexLayout&, std::uint32_t firstInstanceByteOffset) override;
    void SetTexture(unsigned, const FRHITexture&) override;
    void SetUniform(int, int) override;
    void SetUniform(int, unsigned) override;
    void SetUniform(int, float) override;
    void SetUniform(int, const glm::vec2&) override;
    void SetUniform(int, const glm::ivec2&) override;
    void SetUniform(int, const glm::vec3&) override;
    void SetUniform(int, const glm::vec4&) override;
    void SetUniform(int, const glm::mat3&) override;
    void SetUniform(int, const glm::mat4&) override;
    void SetUniformArray(int, const glm::vec3*, std::uint32_t) override;
    void DrawIndexed(std::uint32_t, std::uint32_t) override;
    void DrawIndexedInstanced(std::uint32_t, std::uint32_t, std::uint32_t) override;
    void Draw(std::uint32_t) override;
    bool CheckError(const char*, std::string&) override;
private:
    FOpenGLStateScope state_;
    std::uint64_t generation_;
    std::shared_ptr<FOpenGLFramebufferCache> framebufferCache_;
    bool patches_ = false;
    unsigned vao_ = 0;
    unsigned arrayBuffer_ = 0;
    bool arrayBound_ = false;
    int previousUniform_ = 0, previousSlot_ = 0;
    std::int64_t previousStart_ = 0, previousSize_ = 0;
    std::vector<unsigned> instanceAttributes_;
    std::string error_;
};
