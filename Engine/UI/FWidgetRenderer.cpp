#include "FWidgetRenderer.h"
#include "FWidgetTextureCache.h"
#include "FShaderType.h"
#include "FRHICommandList.h"
#include "../RHI/Vulkan/FVulkanDevice.h"
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include "FOpenGLStateScope.h"
#endif
#include <iostream>
#include <algorithm>

struct FWidgetRenderer::FResources {
    explicit FResources(FRHIDevice& d) : device(d) {}
    FRHIDevice& device;
    FRHIGraphicsPipelineDesc desc = FWidgetSDFShader::Description();
    FRHIGraphicsPipeline* pipeline = nullptr;
    FShaderParameterLayout layout;
    std::unique_ptr<FRHIBuffer> corners, indices, instances;
    std::unique_ptr<FRHITexture> white;
    struct FImage {
        std::weak_ptr<const FWidgetTextureData> source;
        std::unique_ptr<FRHITexture> gpu;
        size_t glyphCount = 0;
        bool bound = false;
        void Unpublish() {
            auto* ptr = gpu.get();
            if (auto data = source.lock()) data->uploaded.compare_exchange_strong(ptr, nullptr);
        }
        ~FImage() { Unpublish(); }
    };
    std::unordered_map<uint32_t, FImage> images;

    bool Prepare(ERHIPixelFormat format, const std::vector<FWidgetSDFShader::FInstance>& data) {
        if (!pipeline || desc.colorFormats.front() != format) {
            desc.colorFormats.front() = format;
            std::string error;
            pipeline = device.GetOrCreatePipeline(desc, error);
            if (!pipeline || !device.BuildShaderParameterLayout(*pipeline, FWidgetSDFShader::Fields(), layout, error)) {
                pipeline = nullptr;
                std::cerr << "[WidgetSDF] " << error << '\n';
                return false;
            }
        }
        const glm::vec2 quad[] = {{0,0}, {1,0}, {1,1}, {0,1}};
        const uint32_t order[] = {0,1,2, 2,3,0};
        if (!corners) corners = device.CreateBuffer(ERHIBufferUsage::Vertex, quad, sizeof(quad));
        if (!indices) indices = device.CreateBuffer(ERHIBufferUsage::Index, order, sizeof(order));
        if (!white) {
            const uint32_t pixel = 0xffffffff;
            FRHITextureDesc t;
            t.width = t.height = 1;
            t.initialData = &pixel;
            white = device.CreateTexture(t);
        }
        const size_t bytes = data.size() * sizeof(data.front());
        if (!instances) instances = device.CreateBuffer(ERHIBufferUsage::Instance, data.data(), bytes);
        else if (!device.UpdateBuffer(*instances, data.data(), bytes)) return false;
        return corners && indices && instances && white;
    }

    void Resolve(const std::shared_ptr<const FWidgetTextureData>& data) {
        auto& image = images[data->id];
        image.bound = false;
        if (image.source.lock() == data && image.gpu) return;
        image.Unpublish();
        image.source.reset();
        if (!image.gpu) {
            FRHITextureDesc t;
            t.width = data->width;
            t.height = data->height;
            t.format = data->alphaOnly ? ERHIPixelFormat::R8 : ERHIPixelFormat::RGBA8;
            t.minFilter = t.magFilter = ERHITextureFilter::Linear;
            // A new device needs the whole published prefix, including zero gutters.
            std::vector<uint8_t> page;
            if (data->alphaOnly) {
                page.resize(size_t(t.width) * t.height);
                for (const auto& g : data->glyphs)
                    for (int y = 0; y < g->height; ++y)
                        std::copy_n(g->pixels.data() + y*g->width, g->width, page.data() + (g->y+y)*t.width + g->x);
                t.initialData = page.data();
            } else t.initialData = data->pixels.data();
            image.gpu = device.CreateTexture(t);
            if (!image.gpu) return;
            image.glyphCount = data->glyphs.size();
        }
        // A renderer may skip snapshots. Replay each missing rectangle once.
        while (image.glyphCount < data->glyphs.size()) {
            const auto& g = *data->glyphs[image.glyphCount];
            if (!device.UpdateR8Region(*image.gpu, g.x, g.y, g.width, g.height, g.pixels.data())) {
                image.gpu.reset();
                return;
            }
            ++image.glyphCount;
        }
        image.source = data;
        data->uploaded.store(image.gpu.get());
    }
};

FWidgetRenderer::FWidgetRenderer(FRHIDevice& device) : resources_(std::make_unique<FResources>(device)) {}
FWidgetRenderer::~FWidgetRenderer() = default;

std::vector<FWidgetRenderer::FBatch> FWidgetRenderer::BuildBatches(const FWidgetDrawList& list) {
    std::vector<FBatch> batches;
    for (uint32_t i = 0; i < list.elements.size(); ++i) {
        const auto& e = list.elements[i];
        const uint32_t texture = e.kind >= FWidgetDrawElement::Image ? e.texture : 0;
        if (batches.empty() || batches.back().texture != texture) batches.push_back({texture, i, 0});
        ++batches.back().count;
    }
    return batches;
}

void FWidgetRenderer::Render(FRHICommandList& commands, const FWidgetDrawList& list, FRHITexture* target, glm::ivec2 framebufferSize) {
    stats_ = {};
    if (list.elements.empty() || list.viewportSize.x <= 0 || list.viewportSize.y <= 0) return;
    auto& r = *resources_;
    auto* vk = dynamic_cast<FVulkanDevice*>(&r.device);
    if (vk && !target) return;
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
    std::unique_ptr<FOpenGLStateScope> scope;
    if (!vk) scope = std::make_unique<FOpenGLStateScope>();
#endif
    FRHIRenderPassDesc pass;
    if (!target && framebufferSize == glm::ivec2(0)) framebufferSize = glm::ivec2(list.viewportSize);
    pass.width = target ? target->Desc().width : framebufferSize.x;
    pass.height = target ? target->Desc().height : framebufferSize.y;
    if (pass.width <= 0 || pass.height <= 0) return;
    if (target) pass.colors.push_back({target, ERHILoadOp::Load, ERHIStoreOp::Store});

    const auto batches = BuildBatches(list);
    const glm::vec2 pixelSize = list.viewportSize / glm::vec2(pass.width, pass.height);
    std::vector<FWidgetSDFShader::FInstance> data;
    data.reserve(list.elements.size());
    for (const auto& e : list.elements) {
        const auto uv = e.uv == glm::vec4(0) ? glm::vec4(0,0,1,1) : e.uv;
        data.push_back({glm::vec4(e.pos, e.size), e.color, e.radii,
                        {float(e.kind), e.borderWidth, e.ringInner, e.ringFill}, uv, e.clipEnabled ? e.clip : glm::vec4(0, 0, list.viewportSize.x, list.viewportSize.y)});
    }
    if (!r.Prepare(target ? target->Desc().format : ERHIPixelFormat::RGBA8, data)) return;
    // Upload before beginning dynamic rendering. A single texture can occur
    // in several non-contiguous runs; preserve their painter's order.
    for (const auto& item : list.textures) r.Resolve(item.second);
    // Resolve first: a new atlas revision can outlive the last list holding its predecessor.
    for (auto it = r.images.begin(); it != r.images.end(); )
        if (it->second.source.expired()) it = r.images.erase(it);
        else ++it;
    stats_.elements = uint32_t(data.size());
    stats_.batches = uint32_t(batches.size());
    commands.BeginRenderPass(pass);
    std::string error;
    if (commands.CheckError("WidgetSDF begin", error)) {
        commands.SetPipeline(*r.pipeline);
        commands.SetVertexInput(*r.corners, r.desc.vertexLayout, r.indices.get());
        for (const auto& batch : batches) {
            FRHITexture* texture = r.white.get();
            if (batch.texture) {
                const auto it = r.images.find(batch.texture);
                if (it == r.images.end() || !list.textures.count(batch.texture)) continue;
                texture = it->second.gpu.get();
                if (!it->second.bound) ++stats_.textures;
                it->second.bound = true;
            }
            const FWidgetSDFShader::FParameters params{list.viewportSize, pixelSize, texture};
            commands.SetParameters(*r.pipeline, &params, r.layout);
            commands.SetInstanceInput(*r.instances, r.desc.instanceLayout, batch.first * sizeof(data.front()));
            commands.DrawIndexedInstanced(6, 0, batch.count);
            ++stats_.drawCalls;
        }
        commands.EndRenderPass();
        commands.CheckError("WidgetSDF end", error);
    }
    if (vk) vk->InvalidateCachedCommandState();
    if (!error.empty()) std::cerr << "[WidgetSDF] " << error << '\n';
}
