#include "RenderCommand.h"
#include "UHybridPresentationPass.h"

#include "FRenderQuality.h"
#include "FRenderTarget.h"
#include "FRHIDevice.h"
#include "FRHICommandList.h"
#include "FGlobalShaderMap.h"
#include "../RHI/Vulkan/FVulkanDevice.h"


#include <algorithm>
#include <limits>
#include <cmath>

FInternalRenderSize ResolveInternalRenderSize(
    int outputWidth, int outputHeight, int ssaa, int maxTextureSize)
{
    if (outputWidth <= 0 || outputHeight <= 0 || (ssaa != 1 && ssaa != 2) ||
        maxTextureSize <= 0)
        return {};
    const std::int64_t width = static_cast<std::int64_t>(outputWidth) * ssaa;
    const std::int64_t height = static_cast<std::int64_t>(outputHeight) * ssaa;
    if (width > maxTextureSize || height > maxTextureSize ||
        width > std::numeric_limits<int>::max() || height > std::numeric_limits<int>::max())
        return {};
    return {static_cast<int>(width), static_cast<int>(height)};
}

UHybridPresentationPass::~UHybridPresentationPass() noexcept
{
    Shutdown();
}

bool UHybridPresentationPass::Init(std::uint64_t contextGeneration,
                                   FRHIDevice& device, std::string* diagnostic)
{
    if (!contextGeneration || !device.IsContextActive() || device.ContextGeneration() != contextGeneration) {
        if (diagnostic) *diagnostic = "Hybrid presentation context generation does not match the active context";
        return false;
    }
    if (IsReady() && device_ == &device && contextGeneration_ == contextGeneration) return true;
    if (IsReady()) Shutdown();
    std::string error; auto* map=device.GlobalShaderMap();
    if (!map || !map->Init(device,error) || !TShaderRef<FPresentShader>(*map)) {
        if (diagnostic) *diagnostic=error.empty() ? "Presentation shader unavailable" : error;
        return false;
    }
    contextGeneration_=contextGeneration; device_=&device;
    if (diagnostic) diagnostic->clear();
    return true;
}

bool UHybridPresentationPass::Resize(int internalWidth, int internalHeight,
                                     std::uint64_t contextGeneration,
                                     std::string* diagnostic)
{
    if (internalWidth <= 0 || internalHeight <= 0 || !device_ || !device_->IsContextActive() ||
        contextGeneration_ != contextGeneration) return false;
    if (hdrTexture_ && width_ == internalWidth && height_ == internalHeight) return true;
    int attachments=0, drawBuffers=0, maxTextureSize=0;
    device_->RenderTargetLimits(attachments,drawBuffers,maxTextureSize);
    if (internalWidth > maxTextureSize || internalHeight > maxTextureSize) {
        if (diagnostic) *diagnostic = "Hybrid HDR output exceeds device limit";
        return false;
    }
    FRHITextureDesc desc; desc.width=internalWidth; desc.height=internalHeight;
    desc.format=ERHIPixelFormat::RGBA16F; desc.renderTarget=true;
    desc.minFilter=desc.magFilter=ERHITextureFilter::Linear;
    auto candidate=device_->CreateTexture(desc);
    if (!candidate) { if (diagnostic) *diagnostic="Hybrid HDR output allocation failed"; return false; }
    ++resourceAllocations_;
    if (hdrTexture_) { hdrTexture_.reset(); ++releasedResources_; }
    hdrTexture_=std::move(candidate);
    width_ = internalWidth;
    height_ = internalHeight;
    ++resourceRevision_;
    if (diagnostic) diagnostic->clear();
    return true;
}

bool UHybridPresentationPass::Present(FRHITexture& hdrInput, FRenderTarget& outputTarget,
                                      const FRenderQuality& quality, int expectedWidth,
                                      int expectedHeight, std::string* diagnostic, const FPostProcessSettings* settings,
                                      bool copyOnly, bool encodeOutput, const FPostProcessDraw* filter)
{
    if (!IsReady() || contextGeneration_ != outputTarget.ContextGeneration() ||
        !outputTarget.IsValidForContext(contextGeneration_) ||
        hdrInput.Desc().width != expectedWidth || hdrInput.Desc().height != expectedHeight)
    {
        if (diagnostic) *diagnostic = "Hybrid presentation rejected invalid input/target/context";
        return false;
    }
    auto commands=device_->CreateCommandList();
    auto* map=device_->GlobalShaderMap();
    if (!commands || !map) { if (diagnostic) *diagnostic="Hybrid presentation resources unavailable"; return false; }
    TShaderRef<FPresentShader> shader(*map);
    if (!shader) { if (diagnostic) *diagnostic="Presentation shader unavailable"; return false; }
    FRHIRenderPassDesc pass; pass.width=outputTarget.Width(); pass.height=outputTarget.Height();
    auto* target=outputTarget.ColorResource();
    if (!target) target=device_->BackbufferTexture();
    if (target) {
        pass.width=target->Desc().width; pass.height=target->Desc().height;
        pass.colors={{target,ERHILoadOp::DontCare}};
    }
    std::string error;
    FPresentShader::FParameters params; params.uHDRInput=&hdrInput; params.uExposureEV=quality.exposureEV; params.uDepthView=quality.depthView ? 1 : 0;
    params.uCopyOnly=copyOnly ? 1 : 0; params.uEncodeOutput=encodeOutput ? 1 : 0;
    if (settings) {
        if (settings->HasExposureBiasEV()) params.uExposureEV=settings->GetExposureBiasEV();
        params.uContrast=settings->Contrast; params.uSaturation=settings->Saturation;
        params.uVignetteIntensity=settings->VignetteIntensity;
    }
    if (filter && !filter->applyExposure) params.uExposureEV = 0.f;
    const auto draw = [&](auto& shader, const void* parameters, const FShaderType& type, unsigned id) {
        FRHIGraphicsPipeline* pipeline = &shader.Pipeline();
        // GL programs are format-independent. Vulkan PSOs include the attachment format.
        if (target && target->Desc().format != ERHIPixelFormat::RGBA8 && dynamic_cast<FVulkanDevice*>(device_)) {
            // Reserve slots 0 and 1 for Present and FXAA.
            const unsigned slot = &type == &FPresentShader::StaticType() ? 0u :
                                  &type == &FPostProcessFXAAShader::StaticType() ? 1u : id + 2;
            const auto key = std::make_pair(target->Desc().format, slot);
            auto& cached = formatPipelines_[key];
            if (!cached) {
                auto desc = type.description();
                desc.permutationId = id;
                desc.colorFormats = {target->Desc().format};
                cached = device_->GetOrCreatePipeline(desc,error);
                if (!cached) { if (diagnostic) *diagnostic=error; return false; }
            }
            pipeline = cached;
        }
        commands->BeginRenderPass(pass);
        if (pipeline == &shader.Pipeline()) commands->SetPipeline(shader.Pipeline());
        else commands->SetPipeline(*pipeline);
        commands->SetParameters(*pipeline,parameters,shader.Layout());
        commands->Draw(3);
        commands->EndRenderPass();
        return true;
    };
    if (filter && filter->fxaa) {
        TShaderRef<FPostProcessFXAAShader> fxaa(*map, 0, diagnostic);
        FPostProcessFXAAShader::FParameters p{&hdrInput, encodeOutput ? 1 : 0};
        if (!fxaa || !draw(fxaa, &p, FPostProcessFXAAShader::StaticType(), 0)) return false;
    } else if (!filter || (!filter->eyeAdaptation && !filter->bloom && !filter->kernel && !filter->before.end && !filter->after.end)) {
        if (!draw(shader,&params,FPresentShader::StaticType(),0)) return false;
    } else {
        using S = FPostProcessFilterShader;
        S::FParameters p;
        p.tonemap = params;
        p.uEyeAdaptation = filter->eyeAdaptation ? filter->eyeAdaptation : &hdrInput;
        p.uAutoExposure = filter->eyeAdaptation ? 1 : 0;
        p.uBloom = filter->bloom ? filter->bloom : &hdrInput;
        p.uBloomIntensity = filter->bloom ? settings->BloomIntensity : 0.f;
        p.uInputScale = std::exp2(params.uExposureEV);
        p.uOriginal = filter->gaussianOriginal ? filter->gaussianOriginal : &hdrInput;
        p.uFilter = glm::vec4(filter->weight,filter->radius,filter->gaussianOriginal ? 1.f : 0.f,encodeOutput ? 1.f : 0.f);
        int count = 0;
        const auto pack = [&](FPostProcessDraw::FRun run, EPostProcessLocation location) {
            for (size_t i = run.begin; i < run.end; ++i) {
                const auto& f = settings->Filters[i];
                if (f.Location != location || !f.Enabled()) continue;
                if (count == S::MaxCount) {
                    if (diagnostic) *diagnostic="Too many point filters";
                    return false;
                }
                auto* group = &p.uPoints[count / 4 * 3];
                const int lane = count++ % 4;
                const float weight = std::min(1.f,f.Weight);
                const float param = f.SafeParams();
                if (lane < 3) { group[0][lane] = weight; group[1][lane] = param; }
                else { group[2].x = weight; group[2].y = param; }
                group[2].z += static_cast<float>(static_cast<unsigned>(f.Type) << (2 * lane));
            }
            return true;
        };
        if (!pack(filter->before,EPostProcessLocation::BeforeTonemap)) return false;
        p.uSplit.x = count;
        if (!pack(filter->after,EPostProcessLocation::AfterTonemap)) return false;
        p.uSplit.y = count;
        const unsigned id = filter->kernel | (count > S::InlineCount ? S::LongList : 0);
        TShaderRef<S> filtered(*map,id,diagnostic);
        if (!filtered || !draw(filtered,&p,S::StaticType(),id)) return false;
    }
    if (!commands->CheckError("Hybrid presentation",error)) { if (diagnostic) *diagnostic=error; return false; }
    if (diagnostic) diagnostic->clear(); return true;
}

void UHybridPresentationPass::Shutdown() noexcept
{
    if (IsRenderingThreadRunning() && !IsInRenderingThread()) {
        EnqueueRenderCommand("ReleasePresentation", [this] { Shutdown(); });
        FlushRenderingCommands();
        return;
    }
    if (contextGeneration_ != 0 && device_ && device_->IsContextActive() &&
        contextGeneration_ == device_->ContextGeneration())
        DeleteCurrentResources();
    else
        ForgetCurrentResources();
}

void UHybridPresentationPass::DeleteCurrentResources() noexcept
{
    if (hdrTexture_) { hdrTexture_.reset(); ++releasedResources_; }
    ForgetCurrentResources();
}

std::uint64_t UHybridPresentationPass::ResourceIdentity() const
{
    std::uint64_t value = 1469598103934665603ull;
    value = (value ^ (hdrTexture_ ? hdrTexture_->ResourceId() : 0)) * 1099511628211ull;
    return value;
}

void UHybridPresentationPass::ForgetCurrentResources() noexcept
{
    hdrTexture_.reset();
    formatPipelines_.clear();
    device_ = nullptr;
    width_ = height_ = 0;
    contextGeneration_ = 0;
}
