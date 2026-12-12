#pragma once

#include <cstdint>
#include <string>

enum class ERHIBackend { OpenGL, Vulkan };
ERHIBackend ResolveRHIBackend(int argc, char** argv, bool bEditor, std::string& outReason);

enum class ERHIPixelFormat { RGB8, RGBA8, BGRA8, SRGBA8, RGB16F, RGBA16F, RGBA32F, RG32UI, Depth24, R8 };
enum class ERHITextureFilter { Nearest, Linear, LinearMipmapLinear };
enum class ERHITextureAddress { ClampToEdge, Repeat };
enum class ERHIBufferUsage { Vertex, Index, Instance, Storage };
enum class ERHIAttributeType { Float, UnsignedInt, UnsignedByte };
enum class ERHIDepthCompare { Less, Equal, Always };
enum class ERHIAccess { Undefined, RenderTarget, DepthWrite, DepthRead, ShaderRead, ShaderWrite, TransferSrc, TransferDst, Present };
enum class ERHIPolygonMode { Fill, Line };
enum class ERHICullMode { None, Back };
enum class ERHIFrontFace { CCW, CW };
enum class ERHILoadOp { Load, Clear, DontCare };
enum class ERHIStoreOp { Store, DontCare };
