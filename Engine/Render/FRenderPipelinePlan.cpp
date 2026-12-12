#include "FRenderPipelinePlan.h"

std::vector<ERenderPass> BuildRenderPipelinePlan(const FRenderFeatures& features)
{
    std::vector<ERenderPass> plan = {
        ERenderPass::DepthPrePass,
        ERenderPass::HardwareGBuffer,
    };

    const bool anyRayTracedEffect = features.rayTracedShadows ||
                                    features.rayTracedGI ||
                                    features.rayTracedReflections ||
                                    features.rayTracedTranslucency;
    if (features.rayTracing && anyRayTracedEffect)
    {
        plan.push_back(ERenderPass::RayTracedEffects);
    }

    plan.push_back(ERenderPass::DiffuseIndirect);
    plan.push_back(ERenderPass::Lights);
    if (features.rayTracing && (features.rayTracedReflections || features.rayTracedTranslucency))
        plan.push_back(ERenderPass::Reflections);
    plan.push_back(ERenderPass::Present);
    return plan;
}
