#pragma once
#include <cstdint>
#include <limits>

struct FRDGTextureHandle { std::uint32_t index = UINT32_MAX; bool IsValid() const { return index != UINT32_MAX; } };
struct FRDGBufferHandle { std::uint32_t index = UINT32_MAX; bool IsValid() const { return index != UINT32_MAX; } };
enum class ERDGPassFlags : std::uint32_t { None=0, Raster=1, NeverCull=2, NoCommandList=4 };
inline ERDGPassFlags operator|(ERDGPassFlags a, ERDGPassFlags b) { return static_cast<ERDGPassFlags>(static_cast<std::uint32_t>(a)|static_cast<std::uint32_t>(b)); }
inline bool HasRDGFlag(ERDGPassFlags flags, ERDGPassFlags flag) { return (static_cast<std::uint32_t>(flags)&static_cast<std::uint32_t>(flag))!=0; }
enum class ERDGAccess { Read, Write, DepthRead, DepthWrite, ShaderWrite };
