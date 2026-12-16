#include "FSceneRenderer.h"
#include "../UI/FWidgetRenderer.h"

#include "ACamera.h"
#include "IRayTracingBackend.h"
#include "FRenderHistory.h"
#include "FRenderMath.h"
#include "RHIDeviceFactory.h"
#include "FRDGBuilder.h"
#include "UHardwareGBuffer.h"
#include "UHardwareRasterizer.h"
#include "UHybridPresentationPass.h"
#include "URasterLightingPass.h"
#include "URayEffectsReconstruction.h"
#include "UVulkanRayTracingBackend.h"
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include "OpenGL/UGL33RayTracingBackend.h"
#endif
#include "UGPUMeshCache.h"
#include "UWorld.h"
#include "FScene.h"
#include "FSceneView.h"
#include "FGlobalShaderMap.h"
#include "Material.h"
#include "RenderCommand.h"
#include "../RHI/Vulkan/FVulkanDevice.h"
#include <cassert>
#include <cstring>

#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

class FSceneRayBackendFactory final : public IRayTracingBackendFactory
{
public:
    void BindVulkan(FRHIDevice& device) {
        delegate_.reset();
        vulkanCreator_ = [&device] { return std::make_unique<UVulkanRayTracingBackend>(device); };
    }
    void BindGL() {
        vulkanCreator_ = {};
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
        delegate_ = std::make_unique<FOpenGLRayTracingBackendFactory>();
#else
        delegate_.reset();
#endif
    }
    void Clear() { vulkanCreator_ = {}; delegate_.reset(); }
    std::unique_ptr<IRayTracingBackend> Create(ERayBackendKind backend, std::string* diagnostic) override {
        if (vulkanCreator_) {
            if (backend == ERayBackendKind::Vulkan) {
                if (diagnostic) diagnostic->clear();
                return vulkanCreator_();
            }
            if (diagnostic) *diagnostic = "OpenGL ray effects are unavailable on Vulkan";
            return {};
        }
        if (delegate_) return delegate_->Create(backend, diagnostic);
        if (diagnostic) *diagnostic = "No ray-effects backend is bound";
        return {};
    }
private:
    std::function<std::unique_ptr<IRayTracingBackend>()> vulkanCreator_;
    std::unique_ptr<IRayTracingBackendFactory> delegate_;
};

namespace
{
void AccumulateFramebufferStats(FRHIDevice* device, std::uint64_t& allocations, std::uint64_t& releases) {
    if (!device) return;
    const auto stats=device->FramebufferStats();
    allocations+=stats.allocations; releases+=stats.releases;
    if (device->IsContextActive()) releases+=stats.live;
}
struct FForwardSceneTextures { FRDGTextureHandle SceneColorHDR; FRDGTextureHandle SceneDepth; };
struct FSceneTextures {
    FRDGTextureHandle GBuffer[8];
    FRDGTextureHandle SceneDepth;
    FRDGTextureHandle SceneColorHDR;
};
class FHardwareWorldRenderExecutor final : public IWorldRenderExecutor
{
public:
    FHardwareWorldRenderExecutor(std::unique_ptr<FRHIDevice>& device, FRHIDevice*& externalDevice, std::uint64_t& framebufferAllocations, std::uint64_t& framebufferReleases, FRDGResourcePool& pool, UGPUMeshCache& meshCache,
                                 UHardwareGBuffer& gbuffer,
                                 UHardwareRasterizer& rasterizer,
                                 URasterLightingPass& lighting,
                                 UHybridPresentationPass& presentation,
                                 FSceneRayBackendFactory& rayBackendFactory,
                                 FRayEffectsScheduler& rayEffects,
                                 URayEffectsReconstruction& reconstruction,
                                 FTemporalSequence& temporalSequence,
                                 FWorldRendererStats& stats)
        : device_(device), externalDevice_(externalDevice), framebufferAllocations_(framebufferAllocations), framebufferReleases_(framebufferReleases), pool_(pool), meshCache_(meshCache), gbuffer_(gbuffer), rasterizer_(rasterizer),
          lighting_(lighting), presentation_(presentation), rayBackendFactory_(rayBackendFactory), rayEffects_(rayEffects),
          reconstruction_(reconstruction), temporalSequence_(temporalSequence),
          stats_(stats)
    {
    }

    FRHIDevice* CurrentDevice() const { return externalDevice_ ? externalDevice_ : device_.get(); }
    void Init() override
    {
        std::string diagnostic;
        const std::uint64_t generation = externalDevice_ ? externalDevice_->ContextGeneration() : ActiveRenderTargetContextGeneration();
        if (!externalDevice_ && (!device_ || device_->ContextGeneration() != generation)) {
            rayEffects_.Shutdown(); reconstruction_.Shutdown(); temporalSequence_.Reset();
            gbuffer_.Release(); meshCache_.SetDevice(nullptr); presentation_.Shutdown(); lighting_.Shutdown(); rasterizer_.Shutdown();
            widgets_.reset();
            AccumulateFramebufferStats(device_.get(),framebufferAllocations_,framebufferReleases_);
            device_ = CreateRHIDevice(ERHIBackend::OpenGL,generation,diagnostic);
        }
        auto* device=CurrentDevice();
        if (!device || !device->IsContextActive()) throw std::runtime_error(diagnostic.empty() ? "Renderer device unavailable" : diagnostic);
        if (!externalDevice_) rayBackendFactory_.BindGL();
        // FP32 preserves exact copy/filter round trips where supported.
        const auto* vk = dynamic_cast<FVulkanDevice*>(device);
        postFormat_ = vk && !vk->SupportsLinearFiltering(ERHIPixelFormat::RGBA32F)
            ? ERHIPixelFormat::RGBA16F : ERHIPixelFormat::RGBA32F;
        meshCache_.SetDevice(device);
        if (!rasterizer_.Init(*device,generation,&diagnostic) || !lighting_.Init(generation,*device,&diagnostic) ||
            !presentation_.Init(generation,*device,&diagnostic)) {
            rayEffects_.Shutdown(); reconstruction_.Shutdown(); temporalSequence_.Reset();
            gbuffer_.Release(); presentation_.Shutdown(); lighting_.Shutdown(); rasterizer_.Shutdown(); meshCache_.SetDevice(nullptr);
            if (!externalDevice_) device_.reset();
            throw std::runtime_error(diagnostic.empty() ? "Hardware renderer initialization failed" : diagnostic);
        }
    }

    bool ExecuteGBufferForComparison(const FRenderScene& scene, FRHIDevice& device, std::string& error) override
    {
        const auto generation = device.ContextGeneration();
        meshCache_.SetDevice(&device);
        if (!rasterizer_.Init(device, generation, &error)) return false;
        auto commands = device.CreateCommandList();
        if (!commands) { error = "comparison command list creation failed"; return false; }
        meshCache_.BeginFrame();
        FRenderQuality quality;
        if (!rasterizer_.RenderDepthPrePass(scene, meshCache_, gbuffer_, generation, device, *commands, &error)) return false;
        for (unsigned i=0; i<8; ++i)
            commands->Transition(*gbuffer_.ColorTexture(i), ERHIAccess::RenderTarget, ERHIAccess::RenderTarget);
        commands->Transition(*gbuffer_.DepthTexture(), ERHIAccess::DepthWrite, ERHIAccess::DepthWrite);
        return commands->CheckError("comparison attachment barriers", error) &&
               rasterizer_.RenderBasePass(scene, quality, meshCache_, gbuffer_, generation, device, *commands, &error) &&
               commands->CheckError("comparison passes", error);
    }

    bool Execute(const FWorldRenderRequest& request) override
    {
        if (CurrentDevice()) CurrentDevice()->PumpReadbacks();
        const auto generation=request.target.ContextGeneration();
        if (externalDevice_) {
            if (!externalDevice_->IsContextActive() || externalDevice_->ContextGeneration()!=generation) return false;
            if (dynamic_cast<FVulkanDevice*>(externalDevice_) && !externalDevice_->BackbufferTexture()) return true;
            if (request.target.Kind()==ERenderTargetKind::DefaultFramebuffer && !externalDevice_->BackbufferTexture()) return true;
        } else if (!device_ || device_->ContextGeneration()!=generation) {
            try { Init(); } catch (const std::exception& e) { LogFailure(e.what()); return false; }
        }
        FPassContext frame{request, generation};
        if (!request.quality.depthView && UHardwareRasterizer::HasTranslucency(request.scene)) {
            frame.translucency = dynamic_cast<FVulkanDevice*>(CurrentDevice()) != nullptr;
            if (!frame.translucency && !warnedGLTranslucency_) {
                std::cerr << "[Renderer] warning: deprecated OpenGL skips forward translucency\n";
                warnedGLTranslucency_ = true;
            }
        }
        if (history_.generation != generation) {
            history_ = {};
            rayHistory_ = {};
        }
        const bool ok = UseDeferredGraph(request) ? BuildDeferredGraph(frame) : BuildForwardGraph(frame);
        // Keep the old pin until Execute has finished reading it. The new
        // extraction is pinned by RDG and is null on failure or Manual.
        for (auto* texture : {rayHistory_.depth, rayHistory_.normal, rayHistory_.identity})
            if (texture) pool_.ReleaseExtraction(texture);
        rayHistory_ = frame.nextRay;
        previousCamera_ = request.scene.camera;
        if (!ok) { temporalSequence_.Reset(); reconstruction_.Reset(); }
        if (history_.texture) pool_.ReleaseExtraction(history_.texture);
        history_ = {frame.nextExposure, generation, request.scene.worldHistoryId,
                    request.internalWidth, request.internalHeight, request.target.Width(), request.target.Height(),
                    request.scene.viewTimeSeconds};
        return ok;
    }

    void Shutdown() noexcept override {
        widgets_.reset();
        // FSceneRenderer resets the owning RDG pool before this hook.
        history_ = {};
        rayHistory_ = {};
    }

private:
    FRayHistoryView rayHistory_;
    FRenderCamera previousCamera_;
    std::uint32_t opticsFrameIndex_ = 0;
    struct FExposureHistory {
        FRHITexture* texture = nullptr;
        std::uint64_t generation = 0, worldId = 0;
        int width = 0, height = 0, outputWidth = 0, outputHeight = 0;
        double time = 0;
    } history_;

    struct FPassContext {
        const FWorldRenderRequest& request;
        std::uint64_t generation;
        std::string diagnostic;
        FRHICommandList* commands = nullptr;
        FRayEffectOutputs rayOutputs;
        FRayHistoryView nextRay;
        FShadowParameters shadow;
        bool translucency = false;
        FRDGTextureHandle bloom, exposure;
        FRHITexture* nextExposure = nullptr;

        FRHITexture* RayShadowMask() const {
            auto* mask = rayOutputs.shadowMaskResource;
            return mask && mask->Desc().width == request.internalWidth &&
                mask->Desc().height == request.internalHeight ? mask : nullptr;
        }
    };
    static bool UseDeferredGraph(const FWorldRenderRequest& request) {
        return IsDeferredShading(request.scene.shadingModel) && !request.quality.depthView;
    }
    bool warnedGLTranslucency_ = false;
    bool warnedGLSun_ = false, warnedSunLimit_ = false, warnedSunShadow_ = false;
    FRDGTextureHandle AddSunDepthPass(FRDGBuilder& graph, FPassContext& frame) {
        const auto& request = frame.request;
        const auto& scene = request.scene;
        if (scene.directionalLights.empty()) return {};
        if (!dynamic_cast<FVulkanDevice*>(CurrentDevice())) {
            if (!warnedGLSun_) std::cerr << "[Renderer] warning: deprecated OpenGL skips directional lights\n";
            warnedGLSun_ = true;
            return {};
        }
        const auto lights = PackRenderLights(scene);
        if (lights.count - lights.points < static_cast<int>(scene.directionalLights.size()) && !warnedSunLimit_) {
            std::cerr << "[Renderer] warning: truncating directional lights at the combined " << lights.Capacity << " light limit\n";
            warnedSunLimit_ = true;
        }
        if (lights.requestedSunShadows > 1 && !warnedSunShadow_) {
            std::cerr << "[Renderer] warning: only the first shadow-casting directional light casts shadows\n";
            warnedSunShadow_ = true;
        }
        const int index = lights.shadowSun;
        if (index < 0 || !request.features.shadows || request.quality.depthView || scene.visibleMeshIndices.empty()) return {};
        FRHITextureDesc desc;
        desc.width = desc.height = request.quality.shadowMapResolution;
        desc.format = ERHIPixelFormat::Depth24;
        desc.depthStencil = true;
        const auto map = graph.CreateTexture(desc, "SunShadowDepth");
        FRDGPassParameters depth;
        depth.accesses.push_back({map, ERDGAccess::DepthWrite, ERHILoadOp::Clear, ERHIStoreOp::Store});
        const auto direction = -lights.positions[index];
        graph.AddPass("SunShadowDepth", &depth, ERDGPassFlags::None, [this,&frame,&graph,map,index,direction](FRHICommandList& commands) {
            if (frame.RayShadowMask() && !frame.translucency) return;
            const auto& scene = frame.request.scene;
            const auto fit = FitSunShadow(scene, direction, frame.request.quality.shadowMapResolution,
                                          CurrentDevice()->ClipSpaceCorrection());
            auto& shadow = frame.shadow;
            shadow.uSunShadowIndex = index;
            // Project into texture space with the same Y orientation as
            // the actual depth viewport, including receiver-plane gradients.
            shadow.uSunMatrix = fit.worldToClip;
            if (FVulkanDevice::InvertsViewportY(false))
                for (int i = 0; i < 4; ++i) shadow.uSunMatrix[i].y *= -1.f;
            shadow.uSunTexel = fit.texelSize;
            shadow.uSunDepthScale = fit.depthScale;
            shadow.uSunShadow = graph.GetTexture(map);
            if (!rasterizer_.RenderShadowDepth(scene, meshCache_, *shadow.uSunShadow, &fit.worldToClip,
                    {frame.request.internalWidth, frame.request.internalHeight}, frame.generation, *CurrentDevice(), commands, &frame.diagnostic)) {
                LogFailure(frame.diagnostic);
                throw std::runtime_error("Directional shadow failed");
            }
        });
        return map;
    }
    FRDGTextureHandle AddShadowDepthPass(FRDGBuilder& graph, FPassContext& frame) {
        const auto& request=frame.request; const auto& scene=request.scene;
        if (!request.features.shadows || request.quality.depthView ||
            scene.usesDefaultPointLight || scene.pointLights.empty() || scene.visibleMeshIndices.empty()) return {};
        int index=-1;
        for (std::size_t i=0;i<scene.pointLights.size() && i<16;++i) {
            const auto& light=scene.pointLights[i];
            if (glm::dot(light.sourceIntensity,light.sourceIntensity)>0.0f) { index=static_cast<int>(i); break; }
        }
        if (index<0) return {};
        const auto position=scene.pointLights[static_cast<std::size_t>(index)].worldPosition;
        float farPlane=1.0f;
        for (const auto& mesh:scene.meshes) if (mesh.hasBounds) for (int corner=0;corner<8;++corner) {
            const glm::vec3 local(corner&1 ? mesh.boundsMax.x : mesh.boundsMin.x,
                                  corner&2 ? mesh.boundsMax.y : mesh.boundsMin.y,
                                  corner&4 ? mesh.boundsMax.z : mesh.boundsMin.z);
            const glm::vec3 world=glm::vec3(mesh.modelTransform*glm::vec4(local,1.0f));
            farPlane=std::max(farPlane,glm::length(world-position)+1.0f+RenderMeshDisplacementReach(mesh));
        }
        frame.shadow.uShadowLightPosition=position;
        frame.shadow.uShadowNear=0.05f; frame.shadow.uShadowFar=farPlane;
        frame.shadow.uShadowTexel=2.0f/static_cast<float>(request.quality.shadowMapResolution);
        FRHITextureDesc desc; desc.width=desc.height=request.quality.shadowMapResolution;
        desc.format=ERHIPixelFormat::Depth24; desc.depthStencil=true; desc.cube=true;
        auto cube=graph.CreateTexture(desc,"PointShadowCube");
        FRDGPassParameters depth; depth.accesses.push_back({cube,ERDGAccess::DepthWrite,ERHILoadOp::Clear,ERHIStoreOp::Store});
        auto* f=&frame; auto* g=&graph;
        graph.AddPass("ShadowDepth",&depth,ERDGPassFlags::None,[this,f,g,cube,index](FRHICommandList& commands) {
            if (f->RayShadowMask() && !f->translucency) return;
            f->shadow.uShadowLightIndex=index;
            f->shadow.uShadowCube=g->GetTexture(cube);
            if (!rasterizer_.RenderPointShadow(f->request.scene,meshCache_,*f->shadow.uShadowCube,
                    f->shadow.uShadowLightPosition,f->shadow.uShadowNear,f->shadow.uShadowFar,
                    {f->request.internalWidth, f->request.internalHeight}, f->generation,*CurrentDevice(),commands,&f->diagnostic,
                    f->request.scene.pointLights[static_cast<std::size_t>(index)].attenuationRadius)) { LogFailure(f->diagnostic); throw std::runtime_error("Point shadow failed"); }
        });
        return cube;
    }
    FSceneTextures AddDepthPrePass(FRDGBuilder& graph, FPassContext& frame) {
        FSceneTextures scene;
        const auto& request=frame.request;
        FRDGPassParameters depth;
        for (unsigned i=0;i<8;++i) {
            scene.GBuffer[i]=graph.CreateTexture(UHardwareGBuffer::PooledColorDesc(i,request.internalWidth,request.internalHeight),(std::string("GBuffer")+std::to_string(i)).c_str());
            depth.accesses.push_back({scene.GBuffer[i],ERDGAccess::Write,ERHILoadOp::Clear,ERHIStoreOp::Store});
        }
        scene.SceneDepth=graph.CreateTexture(UHardwareGBuffer::PooledDepthDesc(request.internalWidth,request.internalHeight),"SceneDepth");
        depth.accesses.push_back({scene.SceneDepth,ERDGAccess::DepthWrite,ERHILoadOp::Clear,ERHIStoreOp::Store});
        auto* f=&frame; auto* g=&graph;
        graph.AddPass("DepthPrePass",&depth,ERDGPassFlags::None,[this,f,g,scene](FRHICommandList& commands) {
            std::array<FRHITexture*,9> textures;
            for(unsigned i=0;i<8;++i) textures[i]=g->GetTexture(scene.GBuffer[i]);
            textures[8]=g->GetTexture(scene.SceneDepth);
            if (!gbuffer_.BindPooled(textures.data(),textures[8],f->request.internalWidth,f->request.internalHeight,f->generation,*CurrentDevice())) throw std::runtime_error("G-buffer pool binding failed");
            f->commands=&commands; if(!RunDepthPrePass(*f)) throw std::runtime_error("DepthPrePass failed");
        });
        return scene;
    }
    void AddBasePass(FRDGBuilder& graph, FPassContext& frame, const FSceneTextures& scene) {
        FRDGPassParameters base;
        for (auto handle:scene.GBuffer) base.accesses.push_back({handle,ERDGAccess::Write,ERHILoadOp::Load,ERHIStoreOp::Store});
        // Only the clear-glass BasePass variant writes depth.
        base.accesses.push_back({scene.SceneDepth,ERDGAccess::DepthWrite,ERHILoadOp::Load,ERHIStoreOp::Store});
        auto* f=&frame;
        graph.AddPass("BasePass",&base,ERDGPassFlags::None,[this,f](FRHICommandList& commands) {
            f->commands=&commands; if(!RunBasePass(*f)) throw std::runtime_error("BasePass failed");
            auto pick=f->request.pick;
            if (!pick) return;
            std::vector<std::pair<std::uintptr_t, std::uintptr_t>> identities(1);
            for (const auto& mesh : f->request.scene.meshes) {
                if (identities.size() <= mesh.objectIdentity) identities.resize(static_cast<size_t>(mesh.objectIdentity)+1);
                identities[mesh.objectIdentity] = {mesh.owner, mesh.componentIdentity};
            }
            const int width=f->request.internalWidth, height=f->request.internalHeight;
            const int x=(std::min)(width-1,(std::max)(0,static_cast<int>(pick->x*width)));
            const int y=(std::min)(height-1,(std::max)(0,static_cast<int>(pick->y*height)));
            auto* identity=gbuffer_.TextureResource(EHardwareGBufferSemantic::Identity);
            if (!identity) { pick->ready.store(true,std::memory_order_release); return; }
            pick->submitted.store(true,std::memory_order_release);
            CurrentDevice()->ReadbackTextureRegion(*identity,x,y,1,1,[pick,identities=std::move(identities)](FRHIReadbackResult&& result) {
                std::uint32_t id=0;
                if (result.ok && result.bytes.size()>=sizeof(id)) {
                    std::memcpy(&id,result.bytes.data(),sizeof(id));
                    pick->ok = true;
                    if (id < identities.size()) {
                        pick->owner = identities[id].first;
                        pick->component = identities[id].second;
                    }
                }
                pick->ready.store(true,std::memory_order_release);
            });
        });
    }
    static FRDGPassParameters LightingInputs(const FSceneTextures& scene) {
        FRDGPassParameters params;
        for (auto handle:scene.GBuffer) params.accesses.push_back({handle,ERDGAccess::Read});
        params.accesses.push_back({scene.SceneDepth,ERDGAccess::Read});
        return params;
    }
    void RenderDiffuseIndirect(FRDGBuilder& graph, FPassContext& frame, const FSceneTextures& scene) {
        auto params=LightingInputs(scene);
        params.accesses.push_back({scene.SceneColorHDR,ERDGAccess::Write,ERHILoadOp::DontCare,ERHIStoreOp::Store});
        graph.AddPass("RenderDiffuseIndirect",&params,ERDGPassFlags::None,[this,&frame,&graph,scene](FRHICommandList& commands) {
            RunLightingStage(frame, commands, ERasterLightingStage::Indirect,
                             *graph.GetTexture(scene.SceneColorHDR), nullptr,
                             frame.rayOutputs.globalIlluminationResource);
        });
    }
    FRDGTextureHandle AddShadowProjectionPass(FRDGBuilder& graph, FPassContext& frame,
                                              const FSceneTextures& scene, FRDGTextureHandle depth, bool sun) {
        if (!depth.IsValid()) return {};
        FRHITextureDesc desc;
        desc.width=frame.request.internalWidth; desc.height=frame.request.internalHeight;
        // Five-tap PCF gives k/5, exactly representable as 51*k in R8 UNORM.
        desc.format=ERHIPixelFormat::R8; desc.renderTarget=true;
        auto mask=graph.CreateTexture(desc,sun ? "SunShadowMask" : "ShadowMask");
        auto params=LightingInputs(scene);
        params.accesses.push_back({depth,ERDGAccess::Read});
        params.accesses.push_back({mask,ERDGAccess::Write,ERHILoadOp::DontCare,ERHIStoreOp::Store});
        graph.AddPass(sun ? "SunShadowProjection" : "ShadowProjection",&params,ERDGPassFlags::None,[this,&frame,&graph,mask,sun](FRHICommandList& commands) {
            if (frame.RayShadowMask()) return;
            RunLightingStage(frame, commands, sun ? ERasterLightingStage::SunProjection : ERasterLightingStage::ShadowProjection, *graph.GetTexture(mask));
        });
        return mask;
    }
    void RenderLights(FRDGBuilder& graph, FPassContext& frame, const FSceneTextures& scene,
                      FRDGTextureHandle cube, FRDGTextureHandle sun) {
        const auto mask = AddShadowProjectionPass(graph, frame, scene, cube, false);
        const auto sunMask = AddShadowProjectionPass(graph, frame, scene, sun, true);
        auto params = LightingInputs(scene);
        if (cube.IsValid()) params.accesses.push_back({cube, ERDGAccess::Read});
        if (sunMask.IsValid()) params.accesses.push_back({sunMask, ERDGAccess::Read});
        if (mask.IsValid()) params.accesses.push_back({mask, ERDGAccess::Read});
        params.accesses.push_back({scene.SceneColorHDR, ERDGAccess::Write, ERHILoadOp::Load, ERHIStoreOp::Store});
        graph.AddPass("LightPass", &params, ERDGPassFlags::None, [this, &frame, &graph, scene, mask, sunMask](FRHICommandList& commands) {
            auto* visibility = frame.RayShadowMask();
            // Projected masks belong to opaque pixels. Keep the original maps
            // and light indices intact for forward shading at a different depth.
            auto directShadow = frame.shadow;
            if (visibility) {
                directShadow.uShadowLightIndex = -1;
                directShadow.uSunShadowIndex = -1;
            }
            directShadow.uSunShadow = !visibility && sunMask.IsValid() ? graph.GetTexture(sunMask) : nullptr;
            if (!visibility && mask.IsValid()) visibility = graph.GetTexture(mask);
            RunLightingStage(frame, commands, ERasterLightingStage::Direct,
                             *graph.GetTexture(scene.SceneColorHDR), visibility, nullptr, &directShadow);
            ++stats_.rasterLightingPasses;
        });
    }
    void RunLightingStage(FPassContext& frame, FRHICommandList& commands, ERasterLightingStage stage,
                          FRHITexture& target, FRHITexture* mask = nullptr, FRHITexture* gi = nullptr,
                          const FShadowParameters* directShadow = nullptr) {
        const auto& request = frame.request;
        if (!lighting_.Render(request.scene, request.quality, gbuffer_, target, *CurrentDevice(),
                              commands, stage, &frame.diagnostic, directShadow ? directShadow : &frame.shadow, mask, gi,
                              frame.rayOutputs.opticalContributionResource && request.features.rayTracedReflections)) {
            LogFailure(frame.diagnostic);
            throw std::runtime_error("Lighting stage failed");
        }
    }
    void AddRayEffectsPass(FRDGBuilder& graph, FPassContext& frame, const FSceneTextures& scene) {
        auto ray=LightingInputs(scene);
        const auto& request = frame.request;
        if (request.backendSelection.selected != ERayBackendKind::OpenGLCompatible &&
            (request.features.rayTracedGI || request.features.rayTracedShadows || request.features.rayTracedTranslucency)) {
            graph.QueueTextureExtraction(scene.SceneDepth, &frame.nextRay.depth);
            graph.QueueTextureExtraction(scene.GBuffer[unsigned(EHardwareGBufferSemantic::ShadingNormal)], &frame.nextRay.normal);
            graph.QueueTextureExtraction(scene.GBuffer[unsigned(EHardwareGBufferSemantic::Identity)], &frame.nextRay.identity);
            frame.nextRay.viewProj = BuildViewProjection(request.scene.camera, CurrentDevice()->ClipSpaceCorrection());
            if (rayHistory_.depth) {
                // Late grid/translucency passes may have rebound depth as an attachment.
                auto depth = graph.RegisterExternalTexture(rayHistory_.depth, "PreviousRayDepth", ERHIAccess::DepthRead);
                ray.accesses.push_back({depth, ERDGAccess::Read});
                for (auto* texture : {rayHistory_.normal, rayHistory_.identity}) {
                    auto previous = graph.RegisterExternalTexture(texture, "PreviousRaySurface", ERHIAccess::ShaderRead);
                    ray.accesses.push_back({previous, ERDGAccess::Read});
                }
            }
        }
        auto* f=&frame;
        graph.AddPass("RayEffects",&ray,ERDGPassFlags::NoCommandList|ERDGPassFlags::NeverCull,[this,f]() { f->commands=nullptr; if(!RunRayEffects(*f)) throw std::runtime_error("RayEffects failed"); });
    }
    void RenderReflections(FRDGBuilder& graph, FPassContext& frame, const FSceneTextures& scene) {
        FRDGPassParameters params;
        params.accesses.push_back({scene.GBuffer[0], ERDGAccess::Read});
        params.accesses.push_back({scene.GBuffer[7], ERDGAccess::Read});
        params.accesses.push_back({scene.SceneColorHDR, ERDGAccess::Write, ERHILoadOp::Load, ERHIStoreOp::Store});
        graph.AddPass("RenderReflections", &params, ERDGPassFlags::None, [this, &frame, &graph, scene](FRHICommandList& commands) {
            if (!lighting_.RenderReflections(gbuffer_, *graph.GetTexture(scene.SceneColorHDR),
                    frame.rayOutputs, *CurrentDevice(), commands, &frame.diagnostic)) {
                LogFailure(frame.diagnostic);
                throw std::runtime_error("Reflection pass failed");
            }
        });
    }
    void RenderTranslucency(FRDGBuilder& graph, FPassContext& frame, FRDGTextureHandle hdr,
                            FRDGTextureHandle depth, FRDGTextureHandle cube, FRDGTextureHandle sun) {
        if (!frame.translucency) return;
        FRDGPassParameters params;
        params.accesses.push_back({hdr, ERDGAccess::Write, ERHILoadOp::Load, ERHIStoreOp::Store});
        params.accesses.push_back({depth, ERDGAccess::DepthRead, ERHILoadOp::Load, ERHIStoreOp::Store});
        if (cube.IsValid()) params.accesses.push_back({cube, ERDGAccess::Read});
        if (sun.IsValid()) params.accesses.push_back({sun, ERDGAccess::Read});
        graph.AddPass("RenderTranslucency", &params, ERDGPassFlags::None,
            [this, &frame, &graph, hdr, depth](FRHICommandList& commands) {
                if (!rasterizer_.RenderTranslucency(frame.request.scene, frame.request.quality, meshCache_,
                        *graph.GetTexture(hdr), *graph.GetTexture(depth), lighting_.EnvironmentResource(),
                        lighting_.IBLTextures(), frame.shadow, frame.generation, *CurrentDevice(), commands,
                        &frame.diagnostic)) {
                    LogFailure(frame.diagnostic);
                    throw std::runtime_error("Forward translucency failed");
                }
            });
    }
    void AddEditorGridPass(FRDGBuilder& graph, FPassContext& frame, FRDGTextureHandle hdr, FRDGTextureHandle depth) {
        if (!frame.request.scene.showGrid || frame.request.quality.depthView ||
            editorGridFailureGeneration_ == frame.generation) return;

        auto& device = *CurrentDevice();
        auto* map = device.GlobalShaderMap();
        std::string diagnostic = "shader map unavailable";
        const auto* shader = map ? map->Find(FEditorGridShader::StaticType(), 0, &diagnostic) : nullptr;
        if (!shader || !shader->pipeline) {
            editorGridFailureGeneration_ = frame.generation;
            LogFailure("Editor grid disabled: " + diagnostic);
            return;
        }

        FRDGPassParameters grid;
        grid.accesses.push_back({hdr, ERDGAccess::Write, ERHILoadOp::Load, ERHIStoreOp::Store});
        grid.accesses.push_back({depth, ERDGAccess::DepthRead, ERHILoadOp::Load, ERHIStoreOp::Store});
        graph.AddPass("EditorGrid", &grid, ERDGPassFlags::Raster, [this, &frame, &device, shader](FRHICommandList& commands) {
            if (!rasterizer_.RenderEditorGrid(frame.request.scene, device, *shader, commands, &frame.diagnostic)) {
                LogFailure(frame.diagnostic);
                throw std::runtime_error("EditorGrid failed");
            }
        });
    }
    FRDGTextureHandle AddPostPass(FRDGBuilder& graph, FPassContext& frame, const char* name,
                                  FRDGTextureHandle input, FRDGTextureHandle output, int width, int height,
                                  FPostProcessDraw draw, FRDGTextureHandle original = {}, bool copy = false) {
        const bool last = output.IsValid();
        if (!last) {
            FRHITextureDesc desc;
            desc.width = width; desc.height = height;
            desc.format = postFormat_; desc.renderTarget = true;
            desc.minFilter = desc.magFilter = ERHITextureFilter::Linear;
            output = graph.CreateTexture(desc, "PostProcess.Linear");
        }
        FRDGPassParameters parameters;
        parameters.accesses.push_back({input, ERDGAccess::Read});
        const auto eye = draw.applyExposure ? frame.exposure : FRDGTextureHandle{};
        if (eye.IsValid()) parameters.accesses.push_back({eye, ERDGAccess::Read});
        const auto bloom = !draw.kernel && !draw.fxaa && !copy ? frame.bloom : FRDGTextureHandle{};
        if (bloom.IsValid()) parameters.accesses.push_back({bloom, ERDGAccess::Read});
        if (original.IsValid()) parameters.accesses.push_back({original, ERDGAccess::Read});
        parameters.accesses.push_back({output, ERDGAccess::Write, ERHILoadOp::DontCare, ERHIStoreOp::Store});
        graph.AddPass(name, &parameters, ERDGPassFlags::NoCommandList,
            [this, &frame, &graph, input, output, original, bloom, eye, last, draw, copy]() mutable {
                auto& source = *graph.GetTexture(input);
                auto intermediate = last ? FRenderTarget() : FRenderTarget::ExternalTexture(*graph.GetTexture(output), frame.generation);
                auto& target = last ? frame.request.target : intermediate;
                if (eye.IsValid()) draw.eyeAdaptation = graph.GetTexture(eye);
                if (bloom.IsValid()) draw.bloom = graph.GetTexture(bloom);
                if (original.IsValid()) draw.gaussianOriginal = graph.GetTexture(original);
                if (!presentation_.Present(source, target, frame.request.quality, source.Desc().width, source.Desc().height,
                        &frame.diagnostic, &frame.request.scene.postProcessSettings, copy, last, &draw)) {
                    LogFailure(frame.diagnostic);
                    throw std::runtime_error("Post-processing pass failed");
                }
                ++stats_.presentPasses;
            });
        return output;
    }

    // Bloom can supply a mip extent and its own pass names, leaving output
    // invalid to obtain a linear transient. Only V mixes with the original.
    FRDGTextureHandle AddGaussianBlurPasses(FRDGBuilder& graph, FPassContext& frame, FRDGTextureHandle input,
                                          int width, int height, float radius, const char* horizontal, const char* vertical,
                                          FPostProcessDraw draw = {}, FRDGTextureHandle output = {}) {
        draw.kernel = FPostProcessFilterShader::Gaussian;
        draw.radius = FPostProcessFilterSettings::SafeRadius(radius);
        const auto h = AddPostPass(graph, frame, horizontal, input, {}, width, height, draw);
        return AddPostPass(graph, frame, vertical, h, output, width, height, draw, input);
    }

    FRDGTextureHandle AddEyeAdaptationPasses(FRDGBuilder& graph, FPassContext& frame, FRDGTextureHandle hdr) {
        const auto& request = frame.request;
        const auto& pp = request.scene.postProcessSettings;
        if (request.quality.depthView || pp.ExposureMethod != EExposureMethod::AutoHistogram) return {};
        if (!dynamic_cast<FVulkanDevice*>(CurrentDevice())) {
            static const bool warned = [] {
                std::cerr << "[Renderer] AutoHistogram requires Vulkan; using Manual exposure on OpenGL.\n";
                return true;
            }();
            (void)warned;
            return {};
        }

        // One row of 16 RGBA texels per tile stores 64 bins.
        const int groupsX = (request.internalWidth + 31) / 32;
        const int groupsY = (request.internalHeight + 31) / 32;
        FRHITextureDesc desc;
        desc.width = groupsX * 16; desc.height = groupsY;
        desc.format = ERHIPixelFormat::RGBA32F; desc.storage = true;
        const auto bins = graph.CreateTexture(desc, "Histogram");
        FRDGPassParameters histogram;
        histogram.accesses.push_back({hdr, ERDGAccess::Read});
        histogram.accesses.push_back({bins, ERDGAccess::ShaderWrite});
        graph.AddPass("PostProcess.Histogram", &histogram, ERDGPassFlags::None,
            [this, &graph, hdr, bins, groupsX, groupsY](FRHICommandList& commands) {
                std::string error;
                auto* shader = CurrentDevice()->GetOrCreateComputeShader("PostProcessHistogram", 0, error);
                if (!shader || !commands.SetComputeShader(*shader)) throw std::runtime_error("Histogram shader: " + error);
                commands.SetTexture(shader->TextureUnit("uScene"), *graph.GetTexture(hdr));
                if (!commands.SetStorageImage("uHistogram", *graph.GetTexture(bins)) ||
                    !commands.Dispatch(groupsX, groupsY, 1) || !commands.CheckError("Histogram", error))
                    throw std::runtime_error("Histogram dispatch failed: " + error);
            });

        FRDGTextureHandle previous;
        if (history_.texture && history_.worldId == request.scene.worldHistoryId &&
            history_.width == request.internalWidth && history_.height == request.internalHeight &&
            history_.outputWidth == request.target.Width() && history_.outputHeight == request.target.Height())
            previous = graph.RegisterExternalTexture(history_.texture, "PreviousExposure", ERHIAccess::ShaderRead);
        desc.width = desc.height = 1;
        const auto eye = graph.CreateTexture(desc, "EyeAdaptation");
        graph.QueueTextureExtraction(eye, &frame.nextExposure);
        FRDGPassParameters adapt;
        adapt.accesses.push_back({bins, ERDGAccess::Read});
        if (previous.IsValid()) adapt.accesses.push_back({previous, ERDGAccess::Read});
        adapt.accesses.push_back({eye, ERDGAccess::ShaderWrite});
        graph.AddPass("PostProcess.EyeAdaptation", &adapt, ERDGPassFlags::None,
            [this, &graph, &request, bins, previous, eye](FRHICommandList& commands) {
                std::string error;
                auto* shader = CurrentDevice()->GetOrCreateComputeShader("PostProcessEyeAdaptation", 0, error);
                if (!shader || !commands.SetComputeShader(*shader)) throw std::runtime_error("Eye adaptation shader: " + error);
                commands.SetTexture(shader->TextureUnit("uHistogram"), *graph.GetTexture(bins));
                commands.SetTexture(shader->TextureUnit("uHistory"), *graph.GetTexture(previous.IsValid() ? previous : bins));
                const auto& settings = request.scene.postProcessSettings;
                const auto finite = [](float value, float fallback) { return std::isfinite(value) ? value : fallback; };
                const float high = std::clamp(finite(settings.AutoExposureMaxEV, 16.f), -32.f, 32.f);
                const float low = std::clamp(finite(settings.AutoExposureMinEV, -4.f), -32.f, high);
                const float up = std::max(0.f, finite(settings.SpeedUp, 3.f));
                const float down = std::max(0.f, finite(settings.SpeedDown, 1.f));
                const float bias = settings.HasExposureBiasEV() ? settings.GetExposureBiasEV() : request.quality.exposureEV;
                const float dt = previous.IsValid() ? static_cast<float>(request.scene.viewTimeSeconds - history_.time) : 0.f;
                commands.SetUniform(shader->UniformLocation("uRangeSpeed"), glm::vec4(low, high, up, down));
                commands.SetUniform(shader->UniformLocation("uFrame"), glm::vec3(std::max(0.f, finite(dt, 0.f)),
                    std::clamp(finite(bias, 0.f), -16.f, 16.f), previous.IsValid() ? 1.f : 0.f));
                if (!commands.SetStorageImage("uExposure", *graph.GetTexture(eye)) ||
                    !commands.Dispatch(1, 1, 1) || !commands.CheckError("EyeAdaptation", error))
                    throw std::runtime_error("Eye adaptation dispatch failed: " + error);
            });
        return eye;
    }

    enum class EBloomStage { Setup, Down, Up };
    FRDGTextureHandle AddBloomPass(FRDGBuilder& graph, const char* name, EBloomStage stage,
                                   FRDGTextureHandle input, int width, int height,
                                   float z = 0, float w = 0, FRDGTextureHandle secondary = {}) {
        FRHITextureDesc desc;
        desc.width = width; desc.height = height;
        desc.format = ERHIPixelFormat::RGBA16F; desc.renderTarget = true;
        desc.minFilter = desc.magFilter = ERHITextureFilter::Linear;
        const auto output = graph.CreateTexture(desc, name);
        FRDGPassParameters pass;
        pass.accesses.push_back({input, ERDGAccess::Read});
        if (secondary.IsValid()) pass.accesses.push_back({secondary, ERDGAccess::Read});
        pass.accesses.push_back({output, ERDGAccess::Write, ERHILoadOp::DontCare, ERHIStoreOp::Store});
        graph.AddPass(name, &pass, ERDGPassFlags::Raster,
            [this, &graph, input, secondary, width, height, stage, z, w](FRHICommandList& commands) {
                std::string error;
                TShaderRef<FPostProcessBloomShader> shader(*CurrentDevice()->GlobalShaderMap(), 0, &error);
                if (!shader) throw std::runtime_error("Bloom shader unavailable: " + error);
                FPostProcessBloomShader::FParameters params;
                params.uHDRInput = graph.GetTexture(input);
                params.uSecondary = secondary.IsValid() ? graph.GetTexture(secondary) : params.uHDRInput;
                params.uStage = static_cast<int>(stage);
                params.uBloomParams = glm::vec4(1.f / width, 1.f / height, z, w);
                commands.SetPipeline(shader.Pipeline());
                commands.SetParameters(shader.Pipeline(), &params, shader.Layout());
                commands.Draw(3);
                if (!commands.CheckError("Bloom", error)) throw std::runtime_error(error);
            });
        return output;
    }

    FRDGTextureHandle AddBloomPasses(FRDGBuilder& graph, FPassContext& frame, FRDGTextureHandle hdr,
                                     bool needsExposure) {
        const auto& pp = frame.request.scene.postProcessSettings;
        int width = frame.request.internalWidth, height = frame.request.internalHeight;
        const float ev = pp.HasExposureBiasEV() ? pp.GetExposureBiasEV() : frame.request.quality.exposureEV;
        const float threshold = std::isfinite(pp.BloomThreshold) ? pp.BloomThreshold : 1.f;
        const auto eye = needsExposure ? frame.exposure : FRDGTextureHandle{};
        const float scale = needsExposure ? std::exp2(ev) : 1.f;
        auto input = AddBloomPass(graph, "PostProcess.Bloom.Setup", EBloomStage::Setup, hdr, width, height,
                                  eye.IsValid() ? -1.f : scale, threshold, eye);
        // UE Bloom1..4 sizes are diameters as percentages of each mip width.
        // UE normalizes by all six quality stages even for a shorter chain.
        constexpr float tintScale = 1.f / 6.f;
        struct FLevel {
            float size, tint;
            const char *down, *horizontal, *vertical, *up;
        };
        static constexpr FLevel levels[] = {
            {0.3f, .3465f, "PostProcess.Bloom.Down2", "PostProcess.Bloom.Blur2.H", "PostProcess.Bloom.Blur2.V", "PostProcess.Bloom.Up2"},
            {1.f, .138f, "PostProcess.Bloom.Down4", "PostProcess.Bloom.Blur4.H", "PostProcess.Bloom.Blur4.V", "PostProcess.Bloom.Up4"},
            {2.f, .1176f, "PostProcess.Bloom.Down8", "PostProcess.Bloom.Blur8.H", "PostProcess.Bloom.Blur8.V", "PostProcess.Bloom.Up8"},
            {10.f, .066f, "PostProcess.Bloom.Down16", "PostProcess.Bloom.Blur16.H", "PostProcess.Bloom.Blur16.V", nullptr}
        };
        struct FMip { FRDGTextureHandle input; int width, height; };
        FMip mips[4];
        for (int i = 0; i < 4; ++i) {
            width = (width + 1) / 2;
            height = (height + 1) / 2;
            input = AddBloomPass(graph, levels[i].down, EBloomStage::Down, input, width, height);
            mips[i] = {input, width, height};
        }
        FRDGTextureHandle sum;
        for (int i = 3; i >= 0; --i) {
            const auto& level = levels[i];
            const auto& mip = mips[i];
            const float radius = mip.width * level.size * .005f * pp.BloomSize;
            auto blur = AddGaussianBlurPasses(graph, frame, mip.input, mip.width, mip.height, radius,
                                              level.horizontal, level.vertical);
            sum = !sum.IsValid() ? blur : AddBloomPass(graph, level.up, EBloomStage::Up, blur, mip.width,
                mip.height, level.tint * tintScale, i == 2 ? levels[3].tint * tintScale : 1.f, sum);
        }
        return sum;
    }

    void AddPostProcessingPasses(FRDGBuilder& graph, FPassContext& frame, FRDGTextureHandle hdr,
                                 FRDGTextureHandle output) {
        const auto& request = frame.request;
        frame.exposure = AddEyeAdaptationPasses(graph, frame, hdr);
        const auto& filters = request.scene.postProcessSettings.Filters;
        const size_t count = request.quality.depthView ? 0 : filters.size();
        using Location = EPostProcessLocation;
        static constexpr const char* names[] = {
            "PostProcess.Tonemap", "PostProcess.Filter.BoxBlur", nullptr, "PostProcess.Filter.Median",
            "PostProcess.Filter.Sharpen", "PostProcess.Filter.SobelEdge", "PostProcess.Filter.Emboss",
            "PostProcess.Filter.Points"
        };
        const auto neighbour = [](const FPostProcessFilterSettings& f) {
            FPostProcessDraw draw;
            draw.kernel = 1 + static_cast<unsigned>(f.Type) - static_cast<unsigned>(EPostProcessFilter::BoxBlur);
            draw.weight = std::min(f.Weight, 1.f);
            draw.radius = f.SafeParams();
            return draw;
        };
        auto input = hdr;
        bool needsExposure = true;
        const auto append = [&](FPostProcessDraw draw, bool before, FRDGTextureHandle destination) {
            // Apply exposure exactly once, either on the first HDR read or
            // in Tonemap. Gaussian V also scales its original for the mix.
            draw.applyExposure = needsExposure;
            needsExposure = false;
            const int width = before ? request.internalWidth : request.target.Width();
            const int height = before ? request.internalHeight : request.target.Height();
            if (!draw.kernel && !request.quality.depthView && request.scene.postProcessSettings.bFXAA) {
                input = AddPostPass(graph, frame, names[0], input, {}, width, height, draw);
                FPostProcessDraw fxaa;
                fxaa.fxaa = true;
                input = AddPostPass(graph, frame, "PostProcess.FXAA", input, destination, width, height, fxaa);
            } else if (draw.kernel == FPostProcessFilterShader::Gaussian)
                input = AddGaussianBlurPasses(graph, frame, input, width, height, draw.radius,
                    "PostProcess.Filter.GaussianBlur.H", "PostProcess.Filter.GaussianBlur.V", draw, destination);
            else
                input = AddPostPass(graph, frame, names[draw.kernel], input, destination, width, height, draw);
        };
        // Stream the sequence with one pending pass. A prefix before an HDR
        // kernel must run on each input texel. The remaining prefix and first
        // LDR suffix stay inside Tonemap, on opposite sides of ACES.
        FPostProcessDraw pending;
        const auto flushPoints = [&] {
            if (!pending.before.end) return;
            FPostProcessDraw points;
            points.kernel = FPostProcessFilterShader::Points;
            points.before = pending.before;
            append(points, true, {});
            pending.before = {};
        };
        unsigned prefixCount = 0;
        for (size_t i = 0; i < count; ++i) {
            const auto& f = filters[i];
            if (f.Location != Location::BeforeTonemap || !f.Enabled()) continue;
            if (f.Type < EPostProcessFilter::BoxBlur) {
                if (!pending.before.end) pending.before.begin = i;
                pending.before.end = i + 1;
                ++prefixCount;
            } else {
                // Bound repeated work per tap. A longer prefix runs once
                // per source pixel at the same HDR extent as the next kernel.
                if (prefixCount > FPostProcessFilterShader::InlineCount) flushPoints();
                prefixCount = 0;
                auto draw = neighbour(f);
                draw.before = pending.before;
                append(draw, true, {});
                pending.before = {};
            }
        }
        const float intensity = request.scene.postProcessSettings.BloomIntensity;
        if (!request.quality.depthView && std::isfinite(intensity) && intensity > 0.f) {
            // Both branches must see the complete HDR chain. Only materialize
            // its point suffix when Bloom needs that texture before Tonemap.
            flushPoints();
            frame.bloom = AddBloomPasses(graph, frame, input, needsExposure);
        }
        for (size_t i = 0; i < count; ++i) {
            const auto& f = filters[i];
            if (f.Location != Location::AfterTonemap || !f.Enabled()) continue;
            if (f.Type < EPostProcessFilter::BoxBlur) {
                if (!pending.after.end) pending.after.begin = i;
                pending.after.end = i + 1;
            } else {
                append(pending, false, {});
                pending = neighbour(f);
            }
        }
#ifdef ENGINE_TEST_HOOKS
        if (request.testPostProcessCopy) {
            append(pending, false, {});
            AddPostPass(graph, frame, "PostProcess.TestCopy", input, output, request.target.Width(), request.target.Height(), {}, {}, true);
            return;
        }
#endif
        append(pending, false, output);
    }
    std::unique_ptr<FWidgetRenderer> widgets_;
    void AddWidgetPass(FRDGBuilder& graph, const FPassContext& frame, FRDGTextureHandle output) {
        const auto& list = frame.request.widgets;
        if (!list || list->elements.empty()) return;
        FRDGPassParameters params;
        params.accesses.push_back({output, ERDGAccess::Write, ERHILoadOp::Load, ERHIStoreOp::Store});
        // The widget renderer owns Begin/End so it can upload before the load pass.
        graph.AddPass("GameUI", &params, ERDGPassFlags::None, [this, &graph, output, list](FRHICommandList& commands) {
            if (!widgets_) widgets_ = std::make_unique<FWidgetRenderer>(*CurrentDevice());
            widgets_->Render(commands, *list, graph.GetTexture(output));
        });
    }
    bool BuildDeferredGraph(FPassContext& frame) {
        const auto& request=frame.request;
        try {
            const bool hasRayEffects=std::find(request.passPlan.begin(),request.passPlan.end(),ERenderPass::RayTracedEffects)!=request.passPlan.end();
            if (!presentation_.Resize(request.internalWidth, request.internalHeight, frame.generation, &frame.diagnostic)) {
                LogFailure(frame.diagnostic);
                return false;
            }
            FRDGBuilder graph(*CurrentDevice(),pool_,frame.generation);
            FRHITextureDesc defaultDesc; defaultDesc.width=request.target.Width(); defaultDesc.height=request.target.Height();
            auto defaultTarget=CurrentDevice()->BackbufferTexture() ? std::unique_ptr<FRHITexture>() : CurrentDevice()->RegisterExternalTexture(defaultDesc,0);
            auto* target=request.target.ColorResource() ? request.target.ColorResource() : (CurrentDevice()->BackbufferTexture() ? CurrentDevice()->BackbufferTexture() : defaultTarget.get());
            if (!target) throw std::runtime_error("Viewport texture registration failed");
            auto output=graph.RegisterExternalTexture(target,"Viewport",ERHIAccess::Undefined,
                request.target.Kind()==ERenderTargetKind::TextureViewport ? ERHIAccess::ShaderRead : ERHIAccess::Undefined);
#ifdef ENGINE_TEST_HOOKS
            if (request.testPostProcessInput) {
                auto hdr = graph.RegisterExternalTexture(request.testPostProcessInput,"SyntheticHDR",ERHIAccess::ShaderRead);
                AddPostProcessingPasses(graph,frame,hdr,output);
                std::cerr << "[RenderGraph] " << graph.Dump();
                graph.Execute([this]() { return CurrentDevice()->CreateCommandList(); });
                return true;
            }
#endif
            auto scene=AddDepthPrePass(graph,frame);
            scene.SceneColorHDR=graph.RegisterExternalTexture(presentation_.HDRResource(),"SceneColorHDR");
            AddBasePass(graph,frame,scene);
            if (hasRayEffects) {
                AddRayEffectsPass(graph, frame, scene);
            } else {
                temporalSequence_.Reset();
                reconstruction_.Reset();
                stats_.temporalFrameIndex = 0;
            }
            // Ray visibility can skip this cube draw. Keep the fallback available
            // until the ray backend and reconstruction have completed this frame.
            const auto cube = AddShadowDepthPass(graph, frame);
            const auto sun = AddSunDepthPass(graph, frame);
            RenderDiffuseIndirect(graph, frame, scene);
            RenderLights(graph, frame, scene, cube, sun);
            if (std::find(request.passPlan.begin(), request.passPlan.end(), ERenderPass::Reflections) != request.passPlan.end())
                RenderReflections(graph, frame, scene);
            RenderTranslucency(graph, frame, scene.SceneColorHDR, scene.SceneDepth, cube, sun);
            AddEditorGridPass(graph,frame,scene.SceneColorHDR,scene.SceneDepth);
            AddPostProcessingPasses(graph,frame,scene.SceneColorHDR,output);
            AddWidgetPass(graph, frame, output);
            const std::string dump=graph.Dump();
            if (dump!=lastGraphDump_) { std::cerr << "[RenderGraph] " << dump; lastGraphDump_=dump; }
            graph.Execute([this]() -> std::unique_ptr<FRHICommandList> { return CurrentDevice()->CreateCommandList(); });
            return true;
        } catch(const std::exception& e) { LogFailure(e.what()); return false; }
    }
    bool BuildForwardGraph(FPassContext& frame) {
        const auto& request=frame.request;
        try {
            int maxColorAttachments=0, maxDrawBuffers=0, maxTextureSize=0;
            CurrentDevice()->RenderTargetLimits(maxColorAttachments,maxDrawBuffers,maxTextureSize);
            const auto validSize=ResolveInternalRenderSize(request.internalWidth,request.internalHeight,1,maxTextureSize);
            if (!validSize.width || !validSize.height) {
                LogFailure("Forward HDR output exceeds device texture-size limit");
                return false;
            }
            gbuffer_.Release();
            FRDGBuilder graph(*CurrentDevice(),pool_,frame.generation);
            auto shadow=AddShadowDepthPass(graph,frame);
            auto sun=AddSunDepthPass(graph,frame);
            FRHITextureDesc color; color.width=request.internalWidth; color.height=request.internalHeight; color.format=ERHIPixelFormat::RGBA16F; color.renderTarget=true;
            color.minFilter=ERHITextureFilter::Linear; color.magFilter=ERHITextureFilter::Linear;
            FRHITextureDesc depthDesc; depthDesc.width=request.internalWidth; depthDesc.height=request.internalHeight; depthDesc.format=ERHIPixelFormat::Depth24; depthDesc.depthStencil=true;
            FForwardSceneTextures scene{graph.CreateTexture(color,"ForwardSceneColorHDR"),graph.CreateTexture(depthDesc,"SceneDepth")};
            FRHITextureDesc defaultDesc; defaultDesc.width=request.target.Width(); defaultDesc.height=request.target.Height();
            auto defaultTarget=CurrentDevice()->BackbufferTexture() ? std::unique_ptr<FRHITexture>() : CurrentDevice()->RegisterExternalTexture(defaultDesc,0);
            auto* target=request.target.ColorResource() ? request.target.ColorResource() : (CurrentDevice()->BackbufferTexture() ? CurrentDevice()->BackbufferTexture() : defaultTarget.get());
            if (!target) throw std::runtime_error("Viewport texture registration failed");
            auto output=graph.RegisterExternalTexture(target,"Viewport",ERHIAccess::Undefined,
                request.target.Kind()==ERenderTargetKind::TextureViewport ? ERHIAccess::ShaderRead : ERHIAccess::Undefined);
            FRDGPassParameters depth,background,base,debug;
            depth.accesses.push_back({scene.SceneDepth,ERDGAccess::DepthWrite,ERHILoadOp::Clear,ERHIStoreOp::Store});
            background.accesses.push_back({scene.SceneDepth,ERDGAccess::Read});
            background.accesses.push_back({scene.SceneColorHDR,ERDGAccess::Write,ERHILoadOp::DontCare,ERHIStoreOp::Store});
            base.accesses.push_back({scene.SceneColorHDR,ERDGAccess::Write,ERHILoadOp::Load,ERHIStoreOp::Store});
            // Clear-glass surfaces use depth writes after the opaque equal-depth phase.
            base.accesses.push_back({scene.SceneDepth,ERDGAccess::DepthWrite,ERHILoadOp::Load,ERHIStoreOp::Store});
            if (sun.IsValid()) base.accesses.push_back({sun,ERDGAccess::Read});
            if (shadow.IsValid()) base.accesses.push_back({shadow,ERDGAccess::Read});
            debug=background;
            auto* f=&frame; auto* g=&graph;
            graph.AddPass("DepthPrePass",&depth,ERDGPassFlags::None,[this,f,g,scene](FRHICommandList& commands) {
                meshCache_.BeginFrame();
                if (!lighting_.PrepareEnvironment(f->request.scene,f->generation,&f->diagnostic) ||
                    !rasterizer_.RenderDepthPrePass(f->request.scene,meshCache_,*g->GetTexture(scene.SceneDepth),f->generation,*CurrentDevice(),commands,f->request.quality.depthView,&f->diagnostic)) {
                    meshCache_.ReleaseUnused(); LogFailure(f->diagnostic); throw std::runtime_error("Forward depth failed");
                }
                if (f->request.quality.depthView) meshCache_.ReleaseUnused();
            });
            if (!request.quality.depthView) {
            graph.AddPass("ForwardBackground",&background,ERDGPassFlags::None,[this,f,g,scene](FRHICommandList& commands) {
                if (!rasterizer_.RenderForwardBackground(f->request.scene,f->request.quality,*g->GetTexture(scene.SceneColorHDR),*g->GetTexture(scene.SceneDepth),lighting_.EnvironmentResource(),false,*CurrentDevice(),commands,&f->diagnostic)) { LogFailure(f->diagnostic); throw std::runtime_error("Forward background failed"); }
            });
            graph.AddPass("ForwardBasePass",&base,ERDGPassFlags::None,[this,f,g,scene](FRHICommandList& commands) {
                bool ok=rasterizer_.RenderForwardBasePass(f->request.scene,f->request.quality,meshCache_,*g->GetTexture(scene.SceneColorHDR),*g->GetTexture(scene.SceneDepth),lighting_.EnvironmentResource(),f->generation,*CurrentDevice(),commands,&f->diagnostic,&f->shadow);
                meshCache_.ReleaseUnused(); if(!ok) { LogFailure(f->diagnostic); throw std::runtime_error("Forward base failed"); }
            });
            RenderTranslucency(graph, frame, scene.SceneColorHDR, scene.SceneDepth, shadow, sun);
            }
            if(request.quality.depthView) graph.AddPass("DepthView",&debug,ERDGPassFlags::None,[this,f,g,scene](FRHICommandList& commands) {
                if(!rasterizer_.RenderForwardBackground(f->request.scene,f->request.quality,*g->GetTexture(scene.SceneColorHDR),*g->GetTexture(scene.SceneDepth),lighting_.EnvironmentResource(),true,*CurrentDevice(),commands,&f->diagnostic)) { LogFailure(f->diagnostic); throw std::runtime_error("Depth view failed"); }
            });
            AddEditorGridPass(graph,frame,scene.SceneColorHDR,scene.SceneDepth);
            AddPostProcessingPasses(graph,frame,scene.SceneColorHDR,output);
            AddWidgetPass(graph, frame, output);
            const auto dump=graph.Dump(); if(dump!=lastGraphDump_) { std::cerr << "[RenderGraph] " << dump; lastGraphDump_=dump; }
            graph.Execute([this]() -> std::unique_ptr<FRHICommandList> { return CurrentDevice()->CreateCommandList(); });
            temporalSequence_.Reset(); reconstruction_.Reset(); stats_.temporalFrameIndex=0; return true;
        } catch(const std::exception& e) { LogFailure(e.what()); return false; }
    }
    void LogFailure(const std::string& diagnostic) const {
        if (!diagnostic.empty()) std::cerr << "[Renderer] " << diagnostic << '\n';
    }
    bool RunDepthPrePass(FPassContext& frame) {
        const auto& request = frame.request;
        meshCache_.BeginFrame();
        if (!lighting_.PrepareEnvironment(request.scene, frame.generation, &frame.diagnostic, true) ||
            !gbuffer_.Resize(request.internalWidth, request.internalHeight, frame.generation) ||
            !rasterizer_.RenderDepthPrePass(request.scene, meshCache_, gbuffer_, frame.generation, *CurrentDevice(), *frame.commands, &frame.diagnostic)) {
            meshCache_.ReleaseUnused(); LogFailure(frame.diagnostic); return false;
        }
        return true;
    }
    bool RunBasePass(FPassContext& frame) {
        const auto& request = frame.request;
        const bool ok = rasterizer_.RenderBasePass(request.scene, request.quality, meshCache_, gbuffer_, frame.generation, *CurrentDevice(), *frame.commands, &frame.diagnostic);
        meshCache_.ReleaseUnused();
        if (!ok) { LogFailure(frame.diagnostic); return false; }
        ++stats_.hardwareGBufferPasses;
        return true;
    }
    bool RunRayEffects(FPassContext& frame) {
        const auto& request = frame.request;
        if (request.quality.depthView) {
            temporalSequence_.Reset(); reconstruction_.Reset(); stats_.temporalFrameIndex = 0;
            return true;
        }
        const ERayBackendKind signatureBackend = rayEffects_.ActiveKind() == ERayBackendKind::None
            ? request.backendSelection.selected : rayEffects_.ActiveKind();
        const std::uint64_t signature = BuildRenderHistorySignature(
            request.scene, request.features, request.quality, request.internalWidth,
            request.internalHeight, signatureBackend, frame.generation, lighting_.EnvironmentRevision());
        if (rayHistory_.depth && IsRayCameraCut(previousCamera_, request.scene.camera))
            temporalSequence_.Reset();
        FTemporalFrame temporal = temporalSequence_.Begin(signature, static_cast<std::uint32_t>(request.quality.temporalFrames));
        if (!temporal.reset) temporal.previous = rayHistory_;
        // Optical rays see a different point when the view changes, even if
        // the primary surface still matches. Restart only their sample sequence.
        const auto& camera = request.scene.camera;
        if (temporal.reset || camera.eye != previousCamera_.eye ||
            camera.right != previousCamera_.right || camera.up != previousCamera_.up ||
            camera.backward != previousCamera_.backward)
            opticsFrameIndex_ = 0;
        else
            ++opticsFrameIndex_;
        temporal.opticsFrameIndex = opticsFrameIndex_;
        stats_.temporalFrameIndex = temporal.frameIndex;
        FRayEffectInputs rayInputs;
        rayInputs.gbuffer = &gbuffer_; rayInputs.scene = &request.scene;
        rayInputs.features = request.features;
        rayInputs.quality = request.quality; rayInputs.environmentTexture = lighting_.EnvironmentTexture();
        rayInputs.environmentResource = lighting_.EnvironmentResource();
        rayInputs.ibl = lighting_.IBLTextures();
        rayInputs.width = request.internalWidth; rayInputs.height = request.internalHeight;
        rayInputs.historySignature = signature; rayInputs.frameIndex = temporal.frameIndex;
        rayInputs.contextGeneration = frame.generation;
        rayInputs.previous = temporal.previous;
#ifdef ENGINE_TEST_HOOKS
        if (FSceneRenderer::hitHistoryForTesting)
            rayInputs.previous = *FSceneRenderer::hitHistoryForTesting;
#endif
        rayInputs.opticsFrameIndex = temporal.opticsFrameIndex;
        rayEffects_.Execute(rayInputs, request.backendSelection, frame.rayOutputs);
        stats_.activeRayBackend = rayEffects_.ActiveKind(); stats_.backendReason = rayEffects_.BackendReason();
        if (rayEffects_.ActiveKind() == ERayBackendKind::None ||
            (!frame.rayOutputs.shadowMaskTarget && !frame.rayOutputs.globalIlluminationTarget && !frame.rayOutputs.opticalContributionTarget &&
             !frame.rayOutputs.shadowMaskResource && !frame.rayOutputs.globalIlluminationResource && !frame.rayOutputs.opticalContributionResource)) {
            temporalSequence_.Reset(); reconstruction_.Reset(); stats_.temporalFrameIndex = 0;
        } else {
            FRayEffectOutputs reconstructed;
            auto commands=CurrentDevice()->CreateCommandList();
            if (commands && reconstruction_.Reconstruct(gbuffer_, frame.rayOutputs, temporal, request.quality, frame.generation, reconstructed, *CurrentDevice(), *commands, &frame.diagnostic))
            {
                frame.rayOutputs = reconstructed;
                frame.nextRay.filteredGI = reconstructed.globalIlluminationResource;
            }
            else {
                // Fall back to a single glass sample. Raw optics are already shader-readable.
                frame.rayOutputs.shadowMaskResource = nullptr;
                frame.rayOutputs.shadowMaskTarget.reset();
                frame.rayOutputs.globalIlluminationResource = nullptr;
                frame.rayOutputs.globalIlluminationTarget.reset();
                reconstruction_.Reset(); temporalSequence_.Reset(); stats_.temporalFrameIndex = 0; LogFailure(frame.diagnostic);
            }
        }
        return true;
    }

    std::unique_ptr<FRHIDevice>& device_;
    FRHIDevice*& externalDevice_;
    std::uint64_t& framebufferAllocations_;
    std::uint64_t& framebufferReleases_;
    FRDGResourcePool& pool_;
    ERHIPixelFormat postFormat_ = ERHIPixelFormat::RGBA32F;
    std::string lastGraphDump_;
    std::uint64_t editorGridFailureGeneration_ = 0;
    UGPUMeshCache& meshCache_;
    UHardwareGBuffer& gbuffer_;
    UHardwareRasterizer& rasterizer_;
    URasterLightingPass& lighting_;
    UHybridPresentationPass& presentation_;
    FSceneRayBackendFactory& rayBackendFactory_;
    FRayEffectsScheduler& rayEffects_;
    URayEffectsReconstruction& reconstruction_;
    FTemporalSequence& temporalSequence_;
    FWorldRendererStats& stats_;
};

} // namespace

FSceneRenderer::FSceneRenderer()
    : graphPool_(std::make_unique<FRDGResourcePool>()),
      hardwareUploadAdapter_(std::make_unique<FRHIMeshUploadAdapter>()),
      hardwareMeshCache_(std::make_unique<UGPUMeshCache>(*hardwareUploadAdapter_)),
      hardwareGBuffer_(std::make_unique<UHardwareGBuffer>()),
      hardwareRasterizer_(std::make_unique<UHardwareRasterizer>()),
      rasterLightingPass_(std::make_unique<URasterLightingPass>()),
      hybridPresentationPass_(std::make_unique<UHybridPresentationPass>()),
      rayBackendFactory_(std::make_unique<FSceneRayBackendFactory>()),
      rayWarningSink_(std::make_unique<FStderrRayEffectsWarningSink>()),
      rayEffectsScheduler_(std::make_unique<FRayEffectsScheduler>(
          *rayBackendFactory_, *rayWarningSink_)),
      rayEffectsReconstruction_(std::make_unique<URayEffectsReconstruction>()),
      temporalSequence_(std::make_unique<FTemporalSequence>())
{
    executor_ = std::make_unique<FHardwareWorldRenderExecutor>(
        renderDevice_, comparisonDevice_, framebufferAllocationsBeforeDevice_, framebufferReleasesBeforeDevice_, *graphPool_, *hardwareMeshCache_, *hardwareGBuffer_, *hardwareRasterizer_,
        *rasterLightingPass_, *hybridPresentationPass_, *rayBackendFactory_, *rayEffectsScheduler_,
        *rayEffectsReconstruction_, *temporalSequence_, stats_);
}

FSceneRenderer::FSceneRenderer(std::unique_ptr<IWorldRenderExecutor> executor)
    : executor_(std::move(executor))
{
}

void FSceneRenderer::SetDevice(FRHIDevice& device)
{
    assert(!initialized_);
    comparisonDevice_=&device;
    if (rayBackendFactory_) {
        if (dynamic_cast<FVulkanDevice*>(&device)) rayBackendFactory_->BindVulkan(device);
        else rayBackendFactory_->BindGL();
    }
}

FSceneRenderer::FSceneRenderer(FRHIDevice& device) : FSceneRenderer()
{
    SetDevice(device);
}

bool FSceneRenderer::RenderFinalForComparison(const FRenderScene& scene, FRHITexture& output, const FRenderQuality& quality, std::string& error
#ifdef ENGINE_TEST_HOOKS
                                               , bool testPostProcessCopy, FRHITexture* testPostProcessInput
#endif
)
{
    if (!comparisonDevice_ || !initialized_) { error="final comparison renderer is not initialized"; return false; }
    if (hardwareRasterizer_) hardwareRasterizer_->ResetShadowCullStats();
    auto target=FRenderTarget::ExternalTexture(output,comparisonDevice_->ContextGeneration());
    FRenderFeatures features=quality.features; features.rayTracing=false;
    const FBackendSelection backend;
    FRenderScene fallback;
    const bool needsFallback = !dynamic_cast<FVulkanDevice*>(comparisonDevice_) &&
        scene.pointLights.empty() && !scene.directionalLights.empty();
    if (needsFallback) { fallback = scene; fallback.EnsurePointLight(); }
    FWorldRenderRequest request{needsFallback ? fallback : scene,target,features,quality,output.Desc().width,output.Desc().height,backend,BuildRenderPipelinePlan(features)};
#ifdef ENGINE_TEST_HOOKS
    request.testPostProcessCopy = testPostProcessCopy;
    request.testPostProcessInput = testPostProcessInput;
#endif
    const bool success=executor_->Execute(request);
    PublishStats();
    if (!success) error="final comparison rendering failed";
    return success;
}

bool FSceneRenderer::RenderGBufferForComparison(const FRenderScene& scene, int width, int height, std::string& error)
{
    FRHIDevice* device = comparisonDevice_;
    if (!device || width <= 0 || height <= 0) { error = "invalid comparison device or dimensions"; return false; }
    const auto generation = device->ContextGeneration();
    hardwareGBuffer_->Release();
    FRHITexture* colors[8]{};
    for (unsigned i = 0; i < 8; ++i) {
        comparisonColors_[i] = device->CreateTexture(UHardwareGBuffer::PooledColorDesc(i, width, height));
        colors[i] = comparisonColors_[i].get();
        if (!colors[i]) { error = "G-buffer color creation failed"; return false; }
    }
    comparisonDepth_ = device->CreateTexture(UHardwareGBuffer::PooledDepthDesc(width, height));
    if (!comparisonDepth_ || !hardwareGBuffer_->BindPooled(colors, comparisonDepth_.get(), width, height, generation, *device)) {
        error = "G-buffer attachment binding failed"; return false;
    }
    return executor_->ExecuteGBufferForComparison(scene, *device, error);
}

bool FSceneRenderer::ReadGBufferForComparison(std::vector<std::vector<std::uint8_t>>& attachments, std::string& error)
{
    if (!comparisonDevice_ || !comparisonDepth_) { error = "comparison G-buffer is unavailable"; return false; }
    for (const auto& color : comparisonColors_)
        if (!color) { error = "comparison G-buffer is unavailable"; return false; }
    struct FReadbackBatch { std::vector<std::vector<std::uint8_t>> bytes=std::vector<std::vector<std::uint8_t>>(9); std::string error; bool ok=true; unsigned callbacks=0; };
    auto batch=std::make_shared<FReadbackBatch>();
    auto request=[&](FRHITexture& texture, unsigned index) {
        comparisonDevice_->ReadbackTexture(texture,[batch,index](FRHIReadbackResult&& result) {
            ++batch->callbacks;
            if (!result.ok) { batch->ok=false; if (batch->error.empty()) batch->error=std::move(result.error); }
            else batch->bytes[index]=std::move(result.bytes);
        });
    };
    error.clear();
    for (unsigned i=0;i<8;++i) request(*comparisonColors_[i],i);
    request(*comparisonDepth_,8);
    comparisonDevice_->FlushReadbacks();
    if (batch->callbacks!=9) { error="comparison readback did not complete"; return false; }
    if (!batch->ok) { error=std::move(batch->error); return false; }
    attachments=std::move(batch->bytes); return true;
}

std::uint64_t FSceneRenderer::GetUITextureHandle(FRHITexture& texture) const
{
    auto* device=comparisonDevice_ ? comparisonDevice_ : renderDevice_.get();
    return device ? device->GetUITextureHandle(texture) : 0;
}

std::uint64_t FSceneRenderer::ComparisonGeometryUploads() const
{
    return hardwareMeshCache_ ? hardwareMeshCache_->Stats().uploads : 0;
}

FSceneRenderer::~FSceneRenderer()
{
    Shutdown();
}

#ifdef ENGINE_TEST_HOOKS
FRHITexture* FSceneRenderer::TemporalRayForTesting(bool shadow) const
{
    return rayEffectsReconstruction_->TemporalRayForTesting(shadow, stats_.temporalFrameIndex & 1u);
}

FRHITexture* FSceneRenderer::FilteredGIForTesting() const
{
    return rayEffectsReconstruction_->FilteredGIForTesting();
}
#endif

void FSceneRenderer::InjectNextRayReconstructionFailureForTesting()
{
    rayEffectsReconstruction_->InjectNextFailureForTesting();
}

void FSceneRenderer::InjectNextIBLBakeFailureForTesting()
{
    rasterLightingPass_->InjectNextIBLBakeFailureForTesting();
}

void FSceneRenderer::Init()
{
    if (IsRenderingThreadRunning() && !IsInRenderingThread()) {
        auto error = std::make_shared<std::exception_ptr>();
        EnqueueRenderCommand("InitSceneRenderer", [this, error] { try { Init(); } catch (...) { *error = std::current_exception(); } });
        FlushRenderingCommands();
        if (*error) std::rethrow_exception(*error);
        return;
    }
    if (initialized_ || !executor_) return;
    executor_->Init();
    initialized_ = true;
    PublishStats();
}

void FSceneRenderer::Shutdown() noexcept
{
    if (IsRenderingThreadRunning() && !IsInRenderingThread()) {
        EnqueueRenderCommand("ReleaseSceneRenderer", [this] { Shutdown(); });
        FlushRenderingCommands();
        return;
    }
    if (!executor_) return;
    if (rayEffectsScheduler_) rayEffectsScheduler_->Shutdown();
    if (rayBackendFactory_) rayBackendFactory_->Clear();
    if (rayEffectsReconstruction_) rayEffectsReconstruction_->Shutdown();
    if (temporalSequence_) temporalSequence_->Reset();
    if (hardwareMeshCache_) hardwareMeshCache_->Clear();
    if (hardwareGBuffer_) hardwareGBuffer_->Release();
    for (auto& color : comparisonColors_) color.reset();
    comparisonDepth_.reset();
    if (graphPool_) graphPool_->Reset(comparisonDevice_ ? comparisonDevice_->ContextGeneration() : ActiveRenderTargetContextGeneration());
    if (rasterLightingPass_) rasterLightingPass_->Shutdown();
    if (hybridPresentationPass_) hybridPresentationPass_->Shutdown();
    if (hardwareRasterizer_) hardwareRasterizer_->Shutdown();
    if (hardwareMeshCache_) hardwareMeshCache_->SetDevice(nullptr);
    AccumulateFramebufferStats(renderDevice_.get(),framebufferAllocationsBeforeDevice_,framebufferReleasesBeforeDevice_);
    renderDevice_.reset();
    executor_->Shutdown();
    comparisonDevice_ = nullptr;
    initialized_ = false;
    stats_.activeRayBackend = ERayBackendKind::None;
    stats_.backendReason.clear();
    PublishStats();
}

void FSceneRenderer::PublishStats()
{
    if (hardwareMeshCache_)
    {
        stats_.geometryUploads = hardwareMeshCache_->Stats().uploads;
        stats_.geometryReuploads = hardwareMeshCache_->Stats().reuploads;
        stats_.residentGeometryResources = hardwareMeshCache_->Stats().residentResources;
        stats_.hardwareDrawCalls = hardwareRasterizer_->IndexedDrawCalls();
        stats_.instancesDrawn = hardwareRasterizer_->InstancesDrawn();
        stats_.instanceBufferUploads = hardwareRasterizer_->InstanceBufferUploads();
        const auto framebufferStats=renderDevice_ ? renderDevice_->FramebufferStats() : FRHIFramebufferStats{};
        const auto lightingStats = rasterLightingPass_->Stats();
        stats_.primaryResourceAllocations = framebufferAllocationsBeforeDevice_ + framebufferStats.allocations + hardwareRasterizer_->ResourceAllocations() +
            hardwareGBuffer_->ResourceAllocations() + graphPool_->AllocationCount() + lightingStats.resourceAllocations;
        stats_.shadowDrawCalls = hardwareRasterizer_->ShadowDrawCalls();
        stats_.shadowCulledDraws = hardwareRasterizer_->ShadowCulledDraws();
        stats_.sunShadowCulledDraws = hardwareRasterizer_->SunShadowCulledDraws();
        stats_.pointShadowCulledDrawsByFace = hardwareRasterizer_->PointShadowCulledDrawsByFace();
        stats_.primaryReleasedResources = framebufferReleasesBeforeDevice_ + framebufferStats.releases + hardwareRasterizer_->ReleasedResources() +
            hardwareGBuffer_->ReleasedResources() + graphPool_->ReleaseCount() + lightingStats.releasedResources;
        stats_.primaryResourceIdentity = hardwareRasterizer_->ResourceIdentity() ^
            hardwareGBuffer_->ResourceIdentity();
        stats_.materialTextureUploads = hardwareRasterizer_->MaterialTextureUploads();
        stats_.gbufferResourceRevision = hardwareGBuffer_->ResourceRevision();
        stats_.environmentTextureUploads = lightingStats.environmentTextureUploads;
        stats_.iblFallbackReason = rasterLightingPass_->IBLFallbackReason();
        stats_.presentationResourceAllocations = hybridPresentationPass_->ResourceAllocations();
        stats_.presentationReleasedResources = hybridPresentationPass_->ReleasedResources();
        stats_.presentationResourceRevision = hybridPresentationPass_->ResourceRevision();
        stats_.presentationResourceIdentity = hybridPresentationPass_->ResourceIdentity();
        stats_.liveMaterialTextures = hardwareRasterizer_->OwnedMaterialTextureCount();
        stats_.liveGBufferTextures = hardwareGBuffer_->OwnedTextureCount();
        stats_.liveGBufferFramebuffers = hardwareGBuffer_->IsComplete() ? 1u : 0u;
        stats_.liveEnvironmentTextures = rasterLightingPass_->EnvironmentResource() ? 1u : 0u;
        stats_.liveHybridHDRTextures = hybridPresentationPass_->HDRResource() ? 1u : 0u;
        stats_.liveHybridFramebuffers = hybridPresentationPass_->HDRResource() ? 1u : 0u;
        const auto& ray = rayEffectsScheduler_->Stats();
        stats_.rayResourceAllocations = ray.resourceAllocations;
        stats_.rayReleasedResources = ray.releasedResources;
        stats_.raySceneUploadAttempts = ray.sceneUploadAttempts;
        stats_.rayBLASUploadAttempts = ray.blasUploadAttempts;
        stats_.rayInstanceUploadAttempts = ray.instanceUploadAttempts;
        stats_.rayMaterialUploadAttempts = ray.materialUploadAttempts;
        stats_.rayOutputAllocationAttempts = ray.outputAllocationAttempts;
        stats_.rayBufferUploadCalls = ray.bufferUploadCalls;
        stats_.rayTextureUploadCalls = ray.textureUploadCalls;
        stats_.rayFactoryCalls = ray.factoryCalls;
        stats_.rayBackendInitializations = ray.backendInitializations;
        stats_.rayBackendCalls = ray.backendCalls;
        stats_.rayDraws = ray.rayDraws;
        stats_.rayDispatches = ray.rayDispatches;
        stats_.rayMemoryBarriers = ray.memoryBarriers;
        stats_.raySceneUploads = ray.sceneUploads;
        stats_.rayBLASUploads = ray.blasUploads;
        stats_.rayBLASBuilds = ray.blasBuilds;
        stats_.rayBLASRebuilds = ray.blasRebuilds;
        stats_.rayBLASReleases = ray.blasReleases;
        stats_.rayBLASReuses = ray.blasReuses;
        stats_.rayTLASBuilds = ray.tlasBuilds;
        stats_.rayDisplacementBakes = ray.displacementBakes;
        stats_.rayDisplacementBakePreviews = ray.displacementBakePreviews;
        stats_.rayDisplacementBakeReductions = ray.displacementBakeReductions;
        stats_.rayBLASBuildMicroseconds = ray.blasBuildMicroseconds;
        stats_.rayDisplacementBakeMicroseconds = ray.displacementBakeMicroseconds;
        stats_.rayTLASBuildMicroseconds = ray.tlasBuildMicroseconds;
        stats_.rayBLASUploadBytes = ray.blasUploadBytes;
        stats_.rayBLASUploadMicroseconds = ray.blasUploadMicroseconds;
        stats_.rayResidentBakedTriangles = ray.residentBakedTriangles;
        stats_.rayResidentBLASTriangles = ray.residentBLASTriangles;
        stats_.rayResidentBLASNodes = ray.residentBLASNodes;
        stats_.rayResidentBLASBytes = ray.residentBLASBytes;
        stats_.rayMaximumBLASDepth = ray.maximumBLASDepth;
        stats_.rayTLASDepth = ray.tlasDepth;
        stats_.rayInstanceUploads = ray.instanceUploads;
        stats_.rayMaterialUploads = ray.materialUploads;
        stats_.rayOutputAllocations = ray.outputAllocations;
        const auto* backend = rayEffectsScheduler_->ActiveBackend();
        stats_.liveRayOutputTextures = backend ? backend->Stats().ownedOutputTextures : 0u;
        stats_.liveRayBLAS = backend ? backend->Stats().residentBLAS : 0u;
        const auto& reconstruction = rayEffectsReconstruction_->Stats();
        stats_.reconstructionResourceAllocations = reconstruction.resourceAllocations;
        stats_.reconstructionReleasedResources = reconstruction.releasedResources;
        stats_.reconstructionPasses = reconstruction.reconstructionPasses;
        stats_.liveReconstructionTextures = reconstruction.ownedTextures;
        stats_.liveReconstructionFramebuffers = reconstruction.ownedFramebuffers;
    }
    const auto timing = GetRenderThreadTiming();
    stats_.gameThreadMs = timing.gameThreadMs;
    stats_.renderThreadMs = timing.renderThreadMs;
    stats_.overlapMs = timing.overlapMs;
    stats_.renderThreadFrames = timing.renderThreadFrames;
    std::lock_guard<std::mutex> lock(publishedStatsMutex_);
    publishedStats_ = stats_;
}

FWorldRendererStats FSceneRenderer::Stats() const
{
    std::lock_guard<std::mutex> lock(publishedStatsMutex_);
    return publishedStats_;
}

FSceneRenderFrame FSceneRenderer::BuildFrame(const UWorld& world, const ACamera& camera, const FSceneRenderFrameInputs& inputs)
{
    assert(IsInGameThread());
    FSceneRenderFrame frame;
    frame.scene = ExtractRenderSceneGameThread(world, camera, inputs.viewOptions, inputs.shadingModel);
    frame.scene.postProcessSettings = world.ResolvePostProcessSettings(camera.eye, inputs.quality.exposureEV);
    if (IsRenderingThreadRunning() && !world.GetRenderScene()) {
        for (auto& instance : frame.scene.meshes) {
            if (instance.materialOverrideKind != ERenderMaterialOverrideKind::ComponentOverride ||
                !instance.materialOverride || !instance.materialOverride->source) continue;
            const Material* original = instance.materialOverride->source;
            auto copy = std::make_shared<Material>(*original);
            instance.materialOverride->source = copy.get();
            for (auto& command : instance.drawCommands) if (command.material == original) command.material = copy.get();
            for (auto& material : frame.scene.materialsByIdentity) if (material.source == original) material.source = copy.get();
            frame.ownedOverrides.push_back(std::move(copy));
        }
    }
    frame.target = inputs.target; frame.features = inputs.features; frame.quality = inputs.quality;
    if (inputs.target) { frame.targetWidth = inputs.target->Width(); frame.targetHeight = inputs.target->Height(); }
    frame.backendSelection = inputs.backendSelection;
    frame.pick = std::move(nextPick_);
    frame.expectedContextGeneration = inputs.expectedContextGeneration ? inputs.expectedContextGeneration :
        (inputs.target ? inputs.target->ContextGeneration() : 0);
    frame.developerRoute = inputs.developerRoute;
    if (inputs.viewOptions) for (const auto* actor : inputs.viewOptions->hiddenActors)
        frame.hiddenActors.insert(reinterpret_cast<std::uintptr_t>(actor));
    return frame;
}

void FSceneRenderer::RenderFrame_RenderThread(FScene* persistentScene, const FSceneRenderFrame& frame)
{
    assert(IsInRenderingThread());
    if (hardwareRasterizer_) hardwareRasterizer_->ResetShadowCullStats();
    const auto finish = [&](bool result) {
        if (!result && frame.pick && !frame.pick->submitted.load(std::memory_order_acquire))
            frame.pick->ready.store(true,std::memory_order_release);
        if (frame.result) *frame.result = result;
        PublishStats();
    };
    if (!frame.target) { finish(false); return; }
    FRenderTarget& target = *frame.target;
    const auto& quality = frame.quality; const auto& backendSelection = frame.backendSelection;
    const std::uint64_t generation = frame.expectedContextGeneration == 0
        ? target.ContextGeneration() : frame.expectedContextGeneration;
    if (!executor_ || !target.IsValidForContext(generation)) { finish(false); return; }
    FRenderScene scene = frame.scene;
    // GL's raster and ray shaders skip suns. Give both paths the usual
    // no-point fallback without modifying the immutable Vulkan snapshot.
    auto* device = comparisonDevice_ ? comparisonDevice_ : renderDevice_.get();
    if (device && !dynamic_cast<FVulkanDevice*>(device) && !scene.directionalLights.empty())
        scene.EnsurePointLight();
    if (persistentScene) AppendRenderSceneProxies(scene, *persistentScene, frame.hiddenActors);
    stats_.drawCommandRebuilds += scene.drawCommandRebuilds;
    stats_.culledInstances = scene.culledInstances;
    stats_.culledDepthDraws = scene.culledDepthDraws;
    stats_.culledBaseDraws = scene.culledBaseDraws;
    stats_.culledTranslucencyDraws = scene.culledTranslucencyDraws;
    FRenderFeatures normalized = frame.features;
    normalized.hardwareRaster = true;
    if (!IsDeferredShading(scene.shadingModel) || quality.depthView) normalized.rayTracing = false;
    FRenderFeatures effective = normalized;
    if (!backendSelection.IsAvailable()) effective.rayTracing = false;
    const std::vector<ERenderPass> passPlan = BuildRenderPipelinePlan(effective);
    stats_.activeRayBackend = ERayBackendKind::None;
    stats_.backendReason = !normalized.rayTracing ? "Ray tracing master is off" :
        (!backendSelection.IsAvailable() && !backendSelection.fallbackReason.empty()
            ? backendSelection.fallbackReason : "No secondary ray effects requested");
    const FRenderQuality sanitizedQuality = SanitizeRenderQuality(quality);
    const FInternalRenderSize internalSize = ResolveInternalRenderSize(frame.targetWidth, frame.targetHeight, sanitizedQuality.ssaa, std::numeric_limits<int>::max());
    if (internalSize.width == 0 || internalSize.height == 0) { finish(false); return; }
    stats_.outputWidth = frame.targetWidth; stats_.outputHeight = frame.targetHeight;
    stats_.internalWidth = internalSize.width; stats_.internalHeight = internalSize.height;
    FWorldRenderRequest request{scene, target, normalized, sanitizedQuality, internalSize.width, internalSize.height, backendSelection, passPlan};
    request.pick = frame.pick;
    request.widgets = frame.widgets;
    const bool rendered=executor_->Execute(request);
    if ((!rendered || !IsDeferredShading(scene.shadingModel) || quality.depthView) && frame.pick &&
        !frame.pick->submitted.load(std::memory_order_acquire))
        frame.pick->ready.store(true,std::memory_order_release);
    finish(rendered);
}

bool FSceneRenderer::Render(UWorld& world, const ACamera& camera, FRenderTarget& target,
                            const FRenderFeatures& features, const FRenderQuality& quality,
                            const FBackendSelection& backendSelection, std::uint64_t expectedContextGeneration,
                            const FSceneViewOptions* viewOptions, int shadingModel,
                            std::shared_ptr<const FWidgetDrawList> widgets)
{
    FSceneRenderFrameInputs inputs; inputs.target = &target; inputs.features = features; inputs.quality = quality;
    inputs.backendSelection = backendSelection; inputs.expectedContextGeneration = expectedContextGeneration;
    inputs.viewOptions = viewOptions; inputs.shadingModel = shadingModel;
    auto frame = BuildFrame(world, camera, inputs); frame.result = std::make_shared<bool>(false);
    frame.widgets = std::move(widgets);
    const auto result = frame.result; FScene* scene = world.GetRenderScene();
    EnqueueRenderCommand("DrawScene", [this, scene, frame = std::move(frame)] { RenderFrame_RenderThread(scene, frame); });
    return IsRenderingThreadRunning() ? true : *result;
}
