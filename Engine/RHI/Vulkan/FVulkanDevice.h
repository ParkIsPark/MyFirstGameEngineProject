#pragma once
#include "../FRHIDevice.h"
#include "../FRHICommandList.h"
#include <cstdint>
#include <memory>
#include <string>
struct GLFWwindow;

class FVulkanDevice : public FRHIDevice {
public:
    FVulkanDevice();
    ~FVulkanDevice() override;
    glm::mat4 ClipSpaceCorrection() const override;
    std::unique_ptr<FRHITexture> CreateTexture(const FRHITextureDesc&) override;
    std::unique_ptr<FRHIBuffer> CreateBuffer(ERHIBufferUsage, const void*, std::size_t) override;
    bool UpdateBuffer(FRHIBuffer&, const void*, std::size_t) override;
    FRHIGraphicsPipeline* GetOrCreatePipeline(const FRHIGraphicsPipelineDesc&, std::string&) override;
    bool UpdateTextureAnisotropy(FRHITexture&, float) override;
    bool DrainErrors() override;
    void GeometryLimits(int&, int&) const override;
    std::uint64_t ContextGeneration() const override;
    bool Initialize(GLFWwindow* window, bool enableValidation, std::string& error);
    void Shutdown();
    bool BeginFrame();
    void ClearAndPresent(const float rgba[4]);
    void PresentRendered();
    void RequestResize(int width, int height);
    void WaitIdle();
    bool CaptureLastPresented(const std::string& pngPath, std::string& error);
    std::uint32_t ValidationMessageCount() const;
    std::uint32_t MinimizedFrameCount() const;
    std::uint64_t RetiredBufferReleaseCount() const;
private:
    friend class FVulkanCommandList;
    struct FState;
    std::unique_ptr<FState> state_;
};

class FVulkanCommandList final : public FRHICommandList {
public:
    explicit FVulkanCommandList(FVulkanDevice& device);
    ~FVulkanCommandList() override;
    void BeginRenderPass(const FRHIRenderPassDesc&) override;
    void EndRenderPass() override;
    void SetPipeline(FRHIGraphicsPipeline&) override;
    void SetCullMode(ERHICullMode) override;
    void SetVertexInput(const FRHIBuffer&, const FRHIVertexLayout&, const FRHIBuffer*) override;
    void SetInstanceInput(FRHIBuffer&, const FRHIVertexLayout&, std::uint32_t) override;
    void SetTexture(unsigned, const FRHITexture&) override;
    void SetUniform(int, int) override;
    void SetUniform(int, unsigned) override;
    void SetUniform(int, float) override;
    void SetUniform(int, const glm::vec2&) override;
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
    void SetUniformBytes(int location, const void* bytes, size_t size);
    void Push();
    FVulkanDevice& device_;
    void* pipeline_ = nullptr;
    std::vector<unsigned char> constants_;
    std::string error_;
    bool rendering_ = false;
};
