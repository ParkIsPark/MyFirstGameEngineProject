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
    glm::vec4 albedoShininess;
    glm::vec4 ambientMirror;
    glm::vec4 specularTilingX;
    glm::vec4 emissiveTilingY;
};
FRHIVertexLayout MeshInstanceLayout();

enum class EMeshDrawPass { Depth, Base, Shadow };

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
};

struct FMeshDrawCommandBuilder {
    static std::vector<FMeshDrawCommand> Build(const FRenderMeshInstance& instance,
                                                std::uint32_t instanceSlot);
};
