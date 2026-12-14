#pragma once
#include "EngineAPI.h"
#include "FWidgetDrawList.h"
class FRHICommandList;
class FRHIDevice;
class FRHITexture;

// Device resources and LastStats belong to the render thread.
class ENGINE_API FWidgetRenderer {
public:
    struct FStats { uint32_t elements = 0, drawCalls = 0, batches = 0, textures = 0; };
    struct FBatch { uint32_t texture, first, count; };
    explicit FWidgetRenderer(FRHIDevice& device);
    ~FWidgetRenderer();
    static std::vector<FBatch> BuildBatches(const FWidgetDrawList& list);
    void Render(FRHICommandList&, const FWidgetDrawList&, FRHITexture* target, glm::ivec2 framebufferSize = {});
    FStats LastStats() const { return stats_; }
private:
    struct FResources;
    std::unique_ptr<FResources> resources_;
    FStats stats_;
};
