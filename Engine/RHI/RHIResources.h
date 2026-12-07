#pragma once
#include "RHIDefinitions.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <string>

enum class EShaderParameterType { Texture, Int, UInt, Float, Vec2, Vec3, Vec4, Mat3, Mat4, Vec3Array };
struct FShaderParameterField { const char* name; std::size_t offset; EShaderParameterType type; std::uint32_t count = 1; };
struct FShaderParameterBinding { std::size_t offset; EShaderParameterType type; int location; unsigned textureUnit; std::uint32_t count; };
struct FShaderParameterLayout { std::vector<FShaderParameterBinding> bindings; };

struct FRHITextureDesc
{
    int width = 0, height = 0;
    ERHIPixelFormat format = ERHIPixelFormat::RGBA8;
    bool renderTarget = false, depthStencil = false, shaderResource = true;
    bool cube = false;
    ERHITextureFilter minFilter = ERHITextureFilter::Nearest, magFilter = ERHITextureFilter::Nearest;
    ERHITextureAddress addressU = ERHITextureAddress::ClampToEdge, addressV = ERHITextureAddress::ClampToEdge;
    const void* initialData = nullptr;
    bool generateMipmaps = false;
    float anisotropy = 1.0f;
};
class FRHITexture
{
public:
    explicit FRHITexture(const FRHITextureDesc& desc) : desc_(desc) { desc_.initialData = nullptr; }
    virtual ~FRHITexture() = default;
    const FRHITextureDesc& Desc() const { return desc_; }
    virtual unsigned NativeHandle() const = 0;
private:
    FRHITextureDesc desc_;
};
class FRHIBuffer
{
public:
    explicit FRHIBuffer(std::size_t size) : size_(size) {}
    virtual ~FRHIBuffer() = default;
    virtual unsigned NativeHandle() const = 0;
    std::size_t Size() const { return size_; }
protected:
    std::size_t size_;
};
struct FRHIVertexAttribute
{
    unsigned location = 0, components = 0;
    ERHIAttributeType type = ERHIAttributeType::Float;
    bool normalized = false;
    std::size_t offset = 0;
    std::uint32_t divisor = 0;
    bool integer = false;
};
struct FRHIVertexLayout { std::vector<FRHIVertexAttribute> attributes; std::size_t stride = 0; };
struct FRHIGraphicsPipelineDesc
{
    std::uint32_t permutationId = 0;
    const char* shaderName = nullptr;
    const char* vertexSource = nullptr;
    const char* geometrySource = nullptr;
    const char* fragmentSource = nullptr;
    FRHIVertexLayout vertexLayout;
    FRHIVertexLayout instanceLayout;
    std::vector<ERHIPixelFormat> colorFormats;
    ERHIPixelFormat depthFormat = ERHIPixelFormat::Depth24;
    bool depthTest = false, depthWrite = false, blend = false;
    ERHIDepthCompare depthCompare = ERHIDepthCompare::Less;
    std::array<unsigned char, 8> colorWriteMask = {{15,15,15,15,15,15,15,15}};
    ERHIPolygonMode polygonMode = ERHIPolygonMode::Fill;
    ERHICullMode cullMode = ERHICullMode::None;
    ERHIFrontFace frontFace = ERHIFrontFace::CCW;
};
class FRHIGraphicsPipeline
{
public:
    virtual ~FRHIGraphicsPipeline() = default;
    virtual int UniformLocation(const char* name) const = 0;
    virtual unsigned NativeHandle() const = 0;
};
struct FRHIColorAttachment
{
    FRHITexture* texture = nullptr;
    ERHILoadOp load = ERHILoadOp::Load;
    ERHIStoreOp store = ERHIStoreOp::Store;
    std::array<float,4> clear = {};
    std::array<std::uint32_t,4> clearUnsigned = {};
};
struct FRHIDepthAttachment
{
    FRHITexture* texture = nullptr;
    unsigned cubeFace = 0;
    ERHILoadOp load = ERHILoadOp::Load;
    ERHIStoreOp store = ERHIStoreOp::Store;
    float clearDepth = 1.0f;
};
struct FRHIRenderPassDesc
{
    std::vector<FRHIColorAttachment> colors;
    FRHIDepthAttachment depth;
    // With no attachments, render to this native framebuffer (zero is the backbuffer).
    unsigned framebuffer = 0;
    int x = 0, y = 0, width = 0, height = 0;
};
