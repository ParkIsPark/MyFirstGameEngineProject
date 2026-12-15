#pragma once
#include "../FRHIDevice.h"
#include "../FRHICommandList.h"
#include "VulkanInclude.h"
#include <cstdint>
#include <memory>
#include <string>
struct GLFWwindow;

enum class EVulkanInitResult { Ok, Unavailable, RequestedDeviceNotFound, Failed };

struct FVulkanNativeInfo {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue graphicsQueue = VK_NULL_HANDLE;
    std::uint32_t queueFamily = 0;
    std::uint32_t swapchainImageCount = 0;
    std::uint32_t minImageCount = 0;
    VkFormat swapchainFormat = VK_FORMAT_UNDEFINED;
};

class FVulkanDevice : public FRHIDevice {
public:
    FVulkanDevice();
    ~FVulkanDevice() override;
    glm::mat4 ClipSpaceCorrection() const override;
    static constexpr bool InvertsViewportY(bool cubeDepth) { return !cubeDepth; }
    FRHITexture* BackbufferTexture() override;
    bool BackbufferStored() const;
    bool UsesLegacyPresentCopy() const;
    std::uint64_t GetUITextureHandle(FRHITexture&) override;
    FRHIUIUV UITextureUV() const override;
    FVulkanNativeInfo NativeInfo() const;
    bool SupportsLinearFiltering(ERHIPixelFormat format) const;
    VkCommandBuffer CurrentFrameCommandBuffer() const;
    void InvalidateCachedCommandState();
    std::uint64_t CurrentFrameRetireSerial() const;
    std::uint64_t CompletedFrameSerial() const;
    static std::uint64_t ContiguousCompletedPrefix(std::uint64_t completed, std::uint64_t submitted, const std::vector<std::uint64_t>& incomplete);
    std::unique_ptr<FRHICommandList> CreateCommandList() override;
    bool ReadbackTexture(FRHITexture&, FRHIReadbackCallback) override;
    bool ReadbackTextureRegion(FRHITexture&, int, int, int, int, FRHIReadbackCallback) override;
    bool ReadbackTextureMip(FRHITexture&, std::uint32_t mip, FRHIReadbackCallback);
    bool ReadbackTextureMipRegion(FRHITexture&, std::uint32_t mip, int, int, int, int, FRHIReadbackCallback);
    bool RequestBackbufferReadback(FRHIReadbackCallback) override;
    void PumpReadbacks() override;
    void FlushReadbacks() override;
    FRHIReadbackStats ReadbackStats() const override;
    std::unique_ptr<FRHITexture> CreateTexture(const FRHITextureDesc&) override;
    std::unique_ptr<FRHIBuffer> CreateBuffer(ERHIBufferUsage, const void*, std::size_t) override;
    bool UpdateBuffer(FRHIBuffer&, const void*, std::size_t) override;
    bool UpdateBufferRange(FRHIBuffer&, std::size_t, const void*, std::size_t) override;
    FRHIGraphicsPipeline* GetOrCreatePipeline(const FRHIGraphicsPipelineDesc&, std::string&) override;
    FRHIShader* GetOrCreateComputeShader(const char*, std::uint32_t, std::string&) override;
    bool BuildShaderParameterLayout(FRHIGraphicsPipeline&, const std::vector<FShaderParameterField>&, FShaderParameterLayout&, std::string&) override;
    FGlobalShaderMap* GlobalShaderMap() override;
    bool UpdateR8Region(FRHITexture&, int, int, int, int, const uint8_t*) override;
    bool UpdateTextureAnisotropy(FRHITexture&, float) override;
    void TextureAnisotropyLimit(bool&, float&) const override;
    bool DrainErrors() override;
    bool SupportsTessellation() const override;
    void GeometryLimits(int&, int&) const override;
    void RenderTargetLimits(int&, int&, int&) const override;
    bool IsContextActive() const override;
    std::uint64_t ContextGeneration() const override;
    EVulkanInitResult Initialize(GLFWwindow* window, bool enableValidation, std::string& error);
    void Shutdown();
    bool BeginFrame();
    void ClearAndPresent(const float rgba[4]);
    void PresentRendered();
    void RequestResize(int width, int height);
    void WaitIdle();
    std::uint32_t ValidationMessageCount() const;
    std::uint32_t MinimizedFrameCount() const;
    std::uint64_t RetiredBufferReleaseCount() const;
    std::uint64_t RetiredTextureReleaseCount() const;
private:
    friend struct FVulkanRetirementTestAccess;
    // Render-thread diagnostics: inspect and collect native retirements without
    // advancing the completed fence serial.
    VkBuffer BufferHandleForTesting(const FRHIBuffer& buffer) const;
    bool BufferPendingRetirementForTesting(VkBuffer buffer) const;
    void CollectRetiredBuffers();
    void UpdateCompletedSerial(bool queueIdle = false);
    friend class FVulkanCommandList;
    struct FState;
    std::unique_ptr<FState> state_;
};

class FVulkanCommandList final : public FRHICommandList {
public:
    explicit FVulkanCommandList(FVulkanDevice& device);
    ~FVulkanCommandList() override;
    void Transition(FRHITexture&, ERHIAccess, ERHIAccess) override;
    bool Transition(FRHIBuffer&, ERHIAccess, ERHIAccess) override;
    bool SetComputeShader(FRHIShader&) override;
    bool SetStorageBuffer(const char*, FRHIBuffer&) override;
    bool SetStorageImage(const char*, FRHITexture&, std::uint32_t mip = 0) override;
    bool Dispatch(std::uint32_t, std::uint32_t, std::uint32_t) override;
    void BeginRenderPass(const FRHIRenderPassDesc&) override;
    void EndRenderPass() override;
    void SetPipeline(FRHIGraphicsPipeline&) override;
    void SetCullMode(ERHICullMode) override;
    void SetVertexInput(const FRHIBuffer&, const FRHIVertexLayout&, const FRHIBuffer*) override;
    void SetInstanceInput(FRHIBuffer&, const FRHIVertexLayout&, std::uint32_t) override;
    void SetTexture(unsigned, const FRHITexture&) override;
    void SetTextureMinFilter(unsigned, const FRHITexture&, ERHITextureFilter) override;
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
    void SetParameters(const FRHIGraphicsPipeline&, const void*, const FShaderParameterLayout&) override;
    void DrawIndexed(std::uint32_t, std::uint32_t) override;
    void DrawIndexedInstanced(std::uint32_t, std::uint32_t, std::uint32_t) override;
    void Draw(std::uint32_t) override;
    bool CheckError(const char*, std::string&) override;
    bool SuspendForTransfer();
    bool ResumeAfterTransfer();
private:
    void SetUniformBytes(int location, const void* bytes, size_t size);
    void Push();
    bool PushCompute();
    FVulkanDevice& device_;
    void* pipeline_ = nullptr;
    FRHIShader* computeShader_ = nullptr;
    std::vector<unsigned char> constants_;
    std::string error_;
    bool rendering_ = false;
    bool defaultTarget_ = false;
    ERHICullMode currentCull_ = ERHICullMode::None;
    FRHIRenderPassDesc activePass_;
    struct FBindings;
    std::unique_ptr<FBindings> bindings_;
};
