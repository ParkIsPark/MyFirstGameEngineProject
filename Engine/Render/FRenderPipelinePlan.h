#pragma once

#include "FRenderFeatures.h"

#include <vector>

enum class ERenderPass
{
    DepthPrePass,
    HardwareGBuffer,
    RayTracedEffects,
    DiffuseIndirect,
    Lights,
    Reflections,
    Present,
};

std::vector<ERenderPass> BuildRenderPipelinePlan(const FRenderFeatures& features);
