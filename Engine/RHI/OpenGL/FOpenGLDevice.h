#pragma once
#include "FRHIDevice.h"
#include <vector>
#include <map>
#include <unordered_set>

// Existing mesh buffers remain owned by the upload adapter until Task 4.
class FOpenGLExternalBuffer final : public FRHIBuffer
{
public:
    FOpenGLExternalBuffer(unsigned name, std::size_t bytes) : FRHIBuffer(bytes), name_(name) {}
    unsigned NativeHandle() const override { return name_; }
private:
    unsigned name_;
};

// Non-owning bridge for texture names supplied by existing GL ray/sky code.
class FOpenGLExternalTexture final : public FRHITexture
{
public:
    FOpenGLExternalTexture(const FRHITextureDesc& desc, unsigned name) : FRHITexture(desc), name_(name) {}
    unsigned NativeHandle() const override { return name_; }
private:
    unsigned name_;
};

class FOpenGLFramebufferCache : public std::enable_shared_from_this<FOpenGLFramebufferCache> {
public:
    explicit FOpenGLFramebufferCache(std::uint64_t generation) : generation_(generation) {}
    ~FOpenGLFramebufferCache();
    unsigned Acquire(const FRHIRenderPassDesc& pass);
    void Invalidate(std::uint64_t resourceId);
    FRHIFramebufferStats Stats() const { return {allocations_,releases_,static_cast<std::uint64_t>(entries_.size())}; }
private:
    std::uint64_t generation_;
    std::uint64_t allocations_=0, releases_=0;
    std::map<std::vector<std::uint64_t>, unsigned> entries_;
    std::unordered_set<std::uint64_t> watchedTextures_;
};

class FOpenGLDevice final : public FRHIDevice
{
public:
    explicit FOpenGLDevice(std::uint64_t generation);
    ~FOpenGLDevice() override;
    static glm::mat4 ClipSpaceCorrectionMatrix();
    glm::mat4 ClipSpaceCorrection() const override;
    std::uint64_t GetUITextureHandle(FRHITexture& texture) override { return texture.NativeHandle(); }
    std::unique_ptr<FRHICommandList> CreateCommandList() override;
    bool ReadbackTexture(FRHITexture&, FRHIReadbackCallback) override;
    bool ReadbackTextureRegion(FRHITexture&, int, int, int, int, FRHIReadbackCallback) override;
    bool RequestBackbufferReadback(FRHIReadbackCallback) override;
    void PumpReadbacks() override;
    void FlushReadbacks() override;
    void CapturePendingBackbuffer(int width, int height);
    FRHIReadbackStats ReadbackStats() const override { return readbackStats_; }
    std::unique_ptr<FRHITexture> CreateTexture(const FRHITextureDesc&) override;
    std::unique_ptr<FRHITexture> RegisterExternalTexture(const FRHITextureDesc& desc, std::uint64_t handle) override { return std::make_unique<FOpenGLExternalTexture>(desc, static_cast<unsigned>(handle)); }
    std::unique_ptr<FRHIBuffer> CreateBuffer(ERHIBufferUsage, const void*, std::size_t) override;
    bool UpdateBuffer(FRHIBuffer&, const void*, std::size_t) override;
    bool UpdateBufferRange(FRHIBuffer&, std::size_t, const void*, std::size_t) override;
    FRHIGraphicsPipeline* GetOrCreatePipeline(const FRHIGraphicsPipelineDesc&, std::string&) override;
    bool BuildShaderParameterLayout(FRHIGraphicsPipeline&, const std::vector<FShaderParameterField>&, FShaderParameterLayout&, std::string&) override;
    FGlobalShaderMap* GlobalShaderMap() override;
    bool UpdateR8Region(FRHITexture&, int, int, int, int, const uint8_t*) override;
    bool UpdateTextureAnisotropy(FRHITexture&, float) override;
    void TextureAnisotropyLimit(bool&, float&) const override;
    bool DrainErrors() override;
    bool SupportsTessellation() const override;
    void GeometryLimits(int&, int&) const override;
    void RasterLightingLimits(int&, int&) const override;
    void RenderTargetLimits(int&, int&, int&) const override;
    std::uint64_t ContextGeneration() const override { return generation_; }
    bool IsContextActive() const override;
    FRHIFramebufferStats FramebufferStats() const override { return framebufferCache_->Stats(); }
    unsigned AcquireFramebuffer(const FRHIRenderPassDesc& pass);
    std::shared_ptr<FOpenGLFramebufferCache> FramebufferCache() const { return framebufferCache_; }
private:
    std::shared_ptr<FOpenGLFramebufferCache> framebufferCache_;
    std::unique_ptr<FGlobalShaderMap> shaderMap_;
    struct FPipelineEntry;
    std::uint64_t generation_;
    std::vector<std::unique_ptr<FPipelineEntry>> pipelines_;
    std::vector<std::pair<FRHIReadbackCallback, FRHIReadbackResult>> readbacks_;
    std::vector<FRHIReadbackCallback> backbufferReadbacks_;
    FRHIReadbackStats readbackStats_;
};
