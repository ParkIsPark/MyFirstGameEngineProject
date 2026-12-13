#pragma once
#include "RHIDefinitions.h"
#include <array>
#include <atomic>
#include <functional>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <string>

enum class EShaderParameterType { Texture, Int, UInt, Float, Vec2, Vec3, Vec4, Mat3, Mat4, Vec3Array, IVec2 };
struct FShaderParameterField {
    const char* name;
    std::size_t offset;
    EShaderParameterType type;
    std::uint32_t count = 1;
    bool vulkanOnly = false; // Deliberately absent from the frozen GL shaders.
};
struct FShaderParameterBinding { std::size_t offset; EShaderParameterType type; int location; unsigned textureUnit; std::uint32_t count; };
struct FShaderParameterLayout { std::vector<FShaderParameterBinding> bindings; };

struct FRHIReadbackResult {
    bool ok = false; std::string error;
    std::uint32_t width = 0, height = 0, layers = 1;
    ERHIPixelFormat format{};
    std::vector<std::uint8_t> bytes;
};
using FRHIReadbackCallback = std::function<void(FRHIReadbackResult&&)>;
struct FRHIReadbackStats {
    std::uint64_t requests=0, stagingAllocations=0, copies=0, completed=0, failed=0, pending=0;
    std::uint64_t immediateSubmissions=0;
    std::uint64_t fullTextureRequests=0, regionRequests=0;
};

struct FRHITextureDesc
{
    int width = 0, height = 0;
    ERHIPixelFormat format = ERHIPixelFormat::RGBA8;
    bool renderTarget = false, depthStencil = false, shaderResource = true;
    bool cube = false;
    bool storage = false;
    // Zero means a normal 2D texture; positive values create a 2D array view.
    std::uint32_t arrayLayers = 0;
    ERHITextureFilter minFilter = ERHITextureFilter::Nearest, magFilter = ERHITextureFilter::Nearest;
    ERHITextureAddress addressU = ERHITextureAddress::ClampToEdge, addressV = ERHITextureAddress::ClampToEdge;
    const void* initialData = nullptr;
    bool generateMipmaps = false;
    float anisotropy = 1.0f;
};
inline std::uint64_t NextRHIResourceId() { static std::atomic<std::uint64_t> next{1}; return next.fetch_add(1, std::memory_order_relaxed); }

class FRHITexture
{
public:
    explicit FRHITexture(const FRHITextureDesc& desc) : desc_(desc) { desc_.initialData = nullptr; }
    virtual ~FRHITexture() { for (const auto& callback : onDestroy_) callback(resourceId_); }
    FRHITexture(const FRHITexture&) = delete;
    FRHITexture& operator=(const FRHITexture&) = delete;
    void OnDestroy(std::function<void(std::uint64_t)> callback) { onDestroy_.push_back(std::move(callback)); }
    const FRHITextureDesc& Desc() const { return desc_; }
    std::uint64_t ResourceId() const { return resourceId_; }
    virtual unsigned NativeHandle() const = 0;
private:
    FRHITextureDesc desc_;
    const std::uint64_t resourceId_ = NextRHIResourceId();
    std::vector<std::function<void(std::uint64_t)>> onDestroy_;
};
class FRHIBuffer
{
public:
    explicit FRHIBuffer(std::size_t size) : size_(size) {}
    virtual ~FRHIBuffer() = default;
    FRHIBuffer(const FRHIBuffer&) = delete;
    FRHIBuffer& operator=(const FRHIBuffer&) = delete;
    virtual unsigned NativeHandle() const = 0;
    // Zero means the buffer cannot currently be released in its creating context.
    virtual std::uint64_t ActiveContextGeneration() const noexcept { return 0; }
    std::size_t Size() const { return size_; }
    std::uint64_t ResourceId() const { return resourceId_; }
protected:
    std::size_t size_;
private:
    const std::uint64_t resourceId_ = NextRHIResourceId();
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
enum class ERHIBlendMode { None, AlphaBlend, Additive, Optical, PremultipliedAlpha };
struct FRHIGraphicsPipelineDesc
{
    std::uint32_t permutationId = 0;
    const char* shaderName = nullptr;
    const char* vertexSource = nullptr;
    const char* tessControlSource = nullptr;
    const char* tessEvaluationSource = nullptr;
    std::uint32_t patchControlPoints = 0; // Zero selects the ordinary triangle list.
    const char* geometrySource = nullptr;
    const char* fragmentSource = nullptr;
    FRHIVertexLayout vertexLayout;
    FRHIVertexLayout instanceLayout;
    std::vector<ERHIPixelFormat> colorFormats;
    ERHIPixelFormat depthFormat = ERHIPixelFormat::Depth24;
    bool depthTest = false, depthWrite = false;
    ERHIBlendMode blendMode = ERHIBlendMode::None;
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
class FRHIShader
{
public:
    virtual ~FRHIShader() = default;
    virtual int UniformLocation(const char* name) const = 0;
    virtual int TextureUnit(const char* name) const = 0;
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
