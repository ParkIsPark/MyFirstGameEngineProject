#include "FMeshDrawCommand.h"
#include "FRenderScene.h"
#include <cstddef>

FRHIVertexLayout MeshInstanceLayout(bool patches)
{
    FRHIVertexLayout result;
    result.stride = sizeof(FMeshInstanceData);
    for (unsigned i = 0; i < 4; ++i)
        result.attributes.push_back({3 + i, 4, ERHIAttributeType::Float, false, offsetof(FMeshInstanceData, model) + i * sizeof(glm::vec4), 1, false});
    // Patch shaders derive the normal matrix to fit the edge chart on 16-slot GL.
    if (!patches) {
        for (unsigned i = 0; i < 3; ++i)
            result.attributes.push_back({7 + i, 3, ERHIAttributeType::Float, false, offsetof(FMeshInstanceData, normal) + i * sizeof(glm::vec3), 1, false});
    }
    result.attributes.push_back({10, 2, ERHIAttributeType::UnsignedInt, false, offsetof(FMeshInstanceData, identities), 1, true});
    result.attributes.push_back({11, 4, ERHIAttributeType::Float, false, offsetof(FMeshInstanceData, baseColorRoughness), 1, false});
    result.attributes.push_back({12, 4, ERHIAttributeType::Float, false, offsetof(FMeshInstanceData, metallicMicroOcclusionAOOpacity), 1, false});
    result.attributes.push_back({13, 4, ERHIAttributeType::Float, false, offsetof(FMeshInstanceData, emissiveTilingX), 1, false});
    result.attributes.push_back({14, 4, ERHIAttributeType::Float, false, offsetof(FMeshInstanceData, tilingY), 1, false});
    return result;
}

std::vector<FMeshDrawCommand> FMeshDrawCommandBuilder::Build(
    const FRenderMeshInstance& instance, std::uint32_t instanceSlot)
{
    std::vector<FMeshDrawCommand> commands;
    if (!instance.mesh) return commands;
    const auto& sections = instance.mesh->Sections();
    commands.reserve(sections.size() * 3);
    for (const auto& section : sections) {
        const FResolvedRenderMaterial* material = nullptr;
        if (instance.materialOverride) material = &*instance.materialOverride;
        else if (!instance.materialSlots.empty()) {
            const std::size_t slot = section.materialSlot < instance.materialSlots.size() ? section.materialSlot : 0;
            material = &instance.materialSlots[slot];
        }
        if (material && material->IsAlphaBlended()) {
            commands.push_back({EMeshDrawPass::Translucency, instance.mesh->AssetId(), instance.mesh, section,
                material->source, material->twoSided, true, instanceSlot, material->bTessellation});
            continue;
        }
        for (auto pass : { EMeshDrawPass::Depth, EMeshDrawPass::Base, EMeshDrawPass::Shadow }) {
            commands.push_back({pass, instance.mesh->AssetId(), instance.mesh, section,
                material ? material->source : nullptr, material && material->twoSided,
                material && material->IsGlass(), instanceSlot,
                material && material->bTessellation});
        }
    }
    return commands;
}
