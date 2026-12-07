#pragma once
#include "RenderGraphDefinitions.h"
#include "RHIResources.h"
#include <string>
#include <vector>

struct FRDGPassAccess {
    FRDGTextureHandle texture;
    ERDGAccess access = ERDGAccess::Read;
    ERHILoadOp load = ERHILoadOp::Load;
    ERHIStoreOp store = ERHIStoreOp::Store;
    std::array<float, 4> clear = {};
    std::array<std::uint32_t, 4> clearUnsigned = {};
    float clearDepth = 1.0f;
};
// Pass parameter types expose this member; callers may add their own fields.
struct FRDGPassParameters { std::vector<FRDGPassAccess> accesses; };
