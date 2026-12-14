#pragma once
#include "RHIResources.h"
#include <glm/glm.hpp>
#include <memory>
#include <string>
class FGlobalShaderMap;
class FRHICommandList;

struct FRHIFramebufferStats { std::uint64_t allocations=0, releases=0, live=0; };
struct FRHIUIUV { float u0,v0,u1,v1; };

class FRHIDevice
{
public:
    virtual ~FRHIDevice() = default;
    // Backbuffer ownership remains with the device; valid only for its current frame.
    virtual FRHITexture* BackbufferTexture() { return nullptr; }
    virtual std::uint64_t GetUITextureHandle(FRHITexture&) { return 0; }
    virtual FRHIUIUV UITextureUV() const { return {0,1,1,0}; }
    virtual glm::mat4 ClipSpaceCorrection() const = 0;
    virtual std::unique_ptr<FRHICommandList> CreateCommandList() = 0;
    virtual bool ReadbackTexture(FRHITexture&, FRHIReadbackCallback) = 0;
    // Region coordinates and returned rows are top-first.
    virtual bool ReadbackTextureRegion(FRHITexture&, int, int, int, int, FRHIReadbackCallback callback) {
        FRHIReadbackResult result; result.error = "Region readback unavailable";
        if (callback) callback(std::move(result));
        return false;
    }
    virtual bool RequestBackbufferReadback(FRHIReadbackCallback) = 0;
    virtual void PumpReadbacks() = 0;
    virtual void FlushReadbacks() = 0;
    virtual FRHIReadbackStats ReadbackStats() const { return {}; }
    virtual std::unique_ptr<FRHITexture> CreateTexture(const FRHITextureDesc&) = 0;
    // Tightly packed single-channel pixels, outside a render pass in the active frame.
    virtual bool UpdateR8Region(FRHITexture&, int, int, int, int, const uint8_t*) { return false; }
    virtual std::unique_ptr<FRHITexture> RegisterExternalTexture(const FRHITextureDesc&, std::uint64_t) { return {}; }
    virtual std::unique_ptr<FRHIBuffer> CreateBuffer(ERHIBufferUsage, const void*, std::size_t) = 0;
    virtual bool UpdateBuffer(FRHIBuffer&, const void*, std::size_t) = 0;
    // Update an existing in-bounds byte range without changing buffer size.
    virtual bool UpdateBufferRange(FRHIBuffer&, std::size_t, const void*, std::size_t) { return false; }
    virtual FRHIGraphicsPipeline* GetOrCreatePipeline(const FRHIGraphicsPipelineDesc&, std::string&) = 0;
    virtual FRHIShader* GetOrCreateComputeShader(const char*, std::uint32_t, std::string& diagnostic) {
        diagnostic = "Compute shaders are unavailable on this RHI device"; return nullptr;
    }
    virtual bool BuildShaderParameterLayout(FRHIGraphicsPipeline&, const std::vector<FShaderParameterField>&, FShaderParameterLayout&, std::string&) { return false; }
    virtual FGlobalShaderMap* GlobalShaderMap() { return nullptr; }
    virtual bool UpdateTextureAnisotropy(FRHITexture&, float) = 0;
    virtual void TextureAnisotropyLimit(bool& supported, float& maximum) const { supported=false; maximum=1.0f; }
    virtual bool DrainErrors() = 0;
    virtual bool SupportsTessellation() const { return false; }
    virtual void GeometryLimits(int& uniformComponents, int& textureUnits) const = 0;
    virtual void RasterLightingLimits(int& uniforms, int& textures) const { GeometryLimits(uniforms, textures); }
    virtual void RenderTargetLimits(int& colorAttachments, int& drawBuffers, int& textureSize) const { colorAttachments=0; drawBuffers=0; textureSize=0; }
    virtual std::uint64_t ContextGeneration() const = 0;
    virtual bool IsContextActive() const { return true; }
    virtual FRHIFramebufferStats FramebufferStats() const { return {}; }
};
