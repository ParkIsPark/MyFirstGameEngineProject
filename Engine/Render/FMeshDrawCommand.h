#pragma once

#include "UMesh.h"
#include "RHIResources.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

struct FRenderMeshInstance;
struct Material;

struct FMeshInstanceData {
    glm::mat4 model;
    glm::mat3 normal;
    glm::uvec2 identities;
    // Vulkan locations 11 through 14. Deprecated GL uses the same layout with
    // converted Phong coefficients and its original texture-coordinate slots.
    glm::vec4 baseColorRoughness;
    glm::vec4 metallicMicroOcclusionAOOpacity;
    glm::vec4 emissiveTilingX;
    glm::vec4 tilingY; // Vulkan: tiling Y, displacement height (TES), specular, unused.
};
FRHIVertexLayout MeshInstanceLayout(bool patches = false);

enum class EMeshDrawPass { Depth, Base, Shadow, Translucency };

// A persistent command contains CPU identities only. GPU resources and the
// winding-dependent pipeline are resolved when a frame is submitted.
struct FMeshDrawCommand {
    EMeshDrawPass pass;
    std::uint64_t assetId;
    const UMesh* mesh;
    FMeshSection section;
    const Material* material;
    bool twoSided;
    bool translucent;
    std::uint32_t instanceSlot;
    bool bTessellation = false;
};

struct FMeshDrawCommandBuilder {
    static std::vector<FMeshDrawCommand> Build(const FRenderMeshInstance& instance,
                                                std::uint32_t instanceSlot);
};
