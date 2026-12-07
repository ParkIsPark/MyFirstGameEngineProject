#pragma once
#include "RHIResources.h"
#include <glm/glm.hpp>
#include <memory>
#include <string>
class FGlobalShaderMap;

class FRHIDevice
{
public:
    virtual ~FRHIDevice() = default;
    virtual glm::mat4 ClipSpaceCorrection() const = 0;
    virtual std::unique_ptr<FRHITexture> CreateTexture(const FRHITextureDesc&) = 0;
    virtual std::unique_ptr<FRHIBuffer> CreateBuffer(ERHIBufferUsage, const void*, std::size_t) = 0;
    virtual bool UpdateBuffer(FRHIBuffer&, const void*, std::size_t) = 0;
    virtual FRHIGraphicsPipeline* GetOrCreatePipeline(const FRHIGraphicsPipelineDesc&, std::string&) = 0;
    virtual bool BuildShaderParameterLayout(FRHIGraphicsPipeline&, const std::vector<FShaderParameterField>&, FShaderParameterLayout&, std::string&) { return false; }
    virtual FGlobalShaderMap* GlobalShaderMap() { return nullptr; }
    virtual bool UpdateTextureAnisotropy(FRHITexture&, float) = 0;
    virtual bool DrainErrors() = 0;
    virtual void GeometryLimits(int& uniformComponents, int& textureUnits) const = 0;
    virtual std::uint64_t ContextGeneration() const = 0;
};
