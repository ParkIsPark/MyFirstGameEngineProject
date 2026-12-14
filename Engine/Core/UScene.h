#pragma once
#include "EngineAPI.h"
#include <vector>
#include <string>
#include "AActor.h"
#include "../Light/ALight.h"
#include "UPostProcessFilter.h"
#include "../Render/FRenderFeatures.h"

class ENGINE_API UScene
{
public:
    /** Screen dimensions */
    int width, height;

    std::vector<float> outputImage;

    std::vector<AActor*> Actors;

    FRenderFeatureOverrides renderOverrides;

    // Equirectangular .hdr environment map path (empty = procedural gradient).
    // Sampled by the GPU paths' skyColor() for background + ambient. [World].
    std::string skyHDRI;

    // Retained educational software-renderer post-process data.
    // Default values are identity (no change).
    UPostProcessFilter filter;

    UScene();
    ~UScene();
};
