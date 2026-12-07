#include "RenderCommand.h"
#include "UHybridPresentationPass.h"

#include "FRenderQuality.h"
#include "FRenderTarget.h"
#include "UHardwareGBuffer.h"
#include "FRHIDevice.h"
#include "FRHICommandList.h"
#include "FGlobalShaderMap.h"


#include <algorithm>
#include <limits>

namespace
{
bool MatchesSize(const FRenderOutputView& view, int width, int height)
{
    return view.valid && view.identity != 0 && view.width == width && view.height == height;
}
bool MatchesSize(const FRHITexture* texture, int width, int height)
{
    return texture && texture->Desc().width == width && texture->Desc().height == height;
}
} // namespace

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
    if (!map || !map->Init(device,error) || !TShaderRef<FCompositeShader>(*map,0) ||
        !TShaderRef<FCompositeShader>(*map,1) || !TShaderRef<FPresentShader>(*map)) {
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

bool UHybridPresentationPass::CompositeHDR(
    const UHardwareGBuffer& gbuffer,
    const FRasterLightingOutput& raster,
    const FRayEffectOutputs& rayEffects,
    const FRenderQuality& quality,
    FRenderOutputView& hdrOutput,
    std::string* diagnostic)
{
    if (!device_ || !device_->IsContextActive()) {
        hdrOutput = {}; if (diagnostic) *diagnostic = "Hybrid HDR composite rejected invalid context"; return false;
    }
    auto commands=device_->CreateCommandList();
    if (!commands) { hdrOutput = {}; if (diagnostic) *diagnostic="Hybrid HDR command list unavailable"; return false; }
    const bool ok=CompositeHDR(gbuffer,raster,rayEffects,quality,hdrOutput,*device_,*commands,diagnostic);
    if (ok) hdrOutput.identity=HDRTexture(); // Legacy GL callers consume a native texture name.
    return ok;
}

bool UHybridPresentationPass::CompositeHDR(
    const UHardwareGBuffer& gbuffer,
    const FRasterLightingOutput& raster,
    const FRayEffectOutputs& rayEffects,
    const FRenderQuality& quality,
    FRenderOutputView& hdrOutput,
    FRHIDevice& device, FRHICommandList& commands,
    std::string* diagnostic, FRHITexture* ambientResource, FRHITexture* directResource)
{
    hdrOutput = {};
    if (!IsReady() || !hdrTexture_ || device_ != &device || !gbuffer.IsComplete() ||
        device.ContextGeneration() != contextGeneration_ ||
        gbuffer.ContextGeneration() != contextGeneration_ ||
        gbuffer.Width() != width_ || gbuffer.Height() != height_ || !raster.valid ||
        !(ambientResource ? MatchesSize(ambientResource,width_,height_) : MatchesSize(raster.environmentAmbientTarget,width_,height_)) ||
        !(directResource ? MatchesSize(directResource,width_,height_) : MatchesSize(raster.unshadowedDirectTarget,width_,height_)) ||
        !((ambientResource || directResource) ? MatchesSize(gbuffer.TextureResource(EHardwareGBufferSemantic::Emissive),width_,height_) : MatchesSize(raster.emissiveTarget,width_,height_)))
    {
        if (diagnostic) *diagnostic = "Hybrid HDR composite rejected invalid inputs/context";
        return false;
    }
    auto validEffect = [&](FRHITexture* resource, const std::optional<FRenderOutputView>& view) {
        return resource ? MatchesSize(resource,width_,height_) : view.has_value() && MatchesSize(*view, width_, height_);
    };
    const bool hasShadowedDirect = validEffect(rayEffects.shadowedDirectResource,rayEffects.shadowedDirectTarget);
    const bool hasGI = validEffect(rayEffects.globalIlluminationResource,rayEffects.globalIlluminationTarget);
    const bool hasOptical = validEffect(rayEffects.opticalContributionResource,rayEffects.opticalContributionTarget);
    auto* map=device.GlobalShaderMap();
    std::string error;
    if (!map || !map->Init(device,error)) { if (diagnostic) *diagnostic=error.empty() ? "Composite shader map unavailable" : error; return false; }
    TShaderRef<FCompositeShader> shader(*map, hasGI ? 1u : 0u);
    if (!shader) { if (diagnostic) *diagnostic="Composite shader unavailable"; return false; }
    FRHITexture* position = gbuffer.TextureResource(EHardwareGBufferSemantic::PositionCoverage);
    if (!position) { if (diagnostic) *diagnostic="Hybrid HDR composite missing position texture"; return false; }
    const FRHITextureDesc textureDesc;
    auto ambient = ambientResource ? nullptr : device.RegisterExternalTexture(textureDesc,raster.environmentAmbientTarget.identity);
    auto* selectedDirect = hasShadowedDirect ? rayEffects.shadowedDirectResource : directResource;
    auto direct = selectedDirect ? nullptr : device.RegisterExternalTexture(textureDesc,hasShadowedDirect ? rayEffects.shadowedDirectTarget->identity : raster.unshadowedDirectTarget.identity);
    auto gi = hasGI && !rayEffects.globalIlluminationResource ? device.RegisterExternalTexture(textureDesc,rayEffects.globalIlluminationTarget->identity) : nullptr;
    auto optical = hasOptical && !rayEffects.opticalContributionResource ? device.RegisterExternalTexture(textureDesc,rayEffects.opticalContributionTarget->identity) : nullptr;
    auto emissive = (ambientResource || directResource) ? nullptr : device.RegisterExternalTexture(textureDesc,raster.emissiveTarget.identity);
    if ((!ambientResource && !ambient) || (!selectedDirect && !direct) ||
        (hasGI && !rayEffects.globalIlluminationResource && !gi) || (hasOptical && !rayEffects.opticalContributionResource && !optical) || (!(ambientResource || directResource) && !emissive)) {
        if (diagnostic) *diagnostic="Hybrid HDR external texture registration failed"; return false;
    }
    FCompositeShader::FParameters params;
    params.uPositionCoverage=position; params.uEnvironmentAmbient=ambientResource ? ambientResource : ambient.get();
    params.uSelectedDirect=selectedDirect ? selectedDirect : direct.get();
    params.uGIRadiance=hasGI && rayEffects.globalIlluminationResource ? rayEffects.globalIlluminationResource : gi.get();
    params.uOpticalContribution=hasOptical && rayEffects.opticalContributionResource ? rayEffects.opticalContributionResource : optical.get(); params.uEmissive=(ambientResource || directResource) ? gbuffer.TextureResource(EHardwareGBufferSemantic::Emissive) : emissive.get();
    params.uHasOpticalContribution=hasOptical ? 1 : 0;
    FRHIRenderPassDesc pass; pass.width=width_; pass.height=height_;
    pass.colors={{hdrTexture_.get(),ERHILoadOp::DontCare}};
    commands.BeginRenderPass(pass); commands.SetPipeline(shader.Pipeline());
    commands.SetParameters(shader.Pipeline(),&params,shader.Layout());
    commands.Draw(3);
    commands.EndRenderPass();
    if (!commands.CheckError("Hybrid HDR composite",error)) { if (diagnostic) *diagnostic=error; return false; }
    (void)quality;
    hdrOutput={0,width_,height_,true};
    if (diagnostic) diagnostic->clear();
    return true;
}

bool UHybridPresentationPass::Present(const FRenderOutputView& hdrInput,
                                      FRenderTarget& outputTarget,
                                      const FRenderQuality& quality,
                                      std::string* diagnostic)
{
    return Present(hdrInput, outputTarget, quality, width_, height_, diagnostic);
}

bool UHybridPresentationPass::Present(const FRenderOutputView& hdrInput,
                                      FRenderTarget& outputTarget,
                                      const FRenderQuality& quality,
                                      int expectedWidth, int expectedHeight,
                                      std::string* diagnostic, FRHITexture* inputResource)
{
    if (!IsReady() || contextGeneration_ != outputTarget.ContextGeneration() ||
        !outputTarget.IsValidForContext(contextGeneration_) ||
        !(inputResource ? MatchesSize(inputResource,expectedWidth,expectedHeight) : MatchesSize(hdrInput,expectedWidth,expectedHeight)))
    {
        if (diagnostic) *diagnostic = "Hybrid presentation rejected invalid input/target/context";
        return false;
    }
    FRHITextureDesc desc; desc.width=expectedWidth; desc.height=expectedHeight;
    auto external = inputResource ? std::unique_ptr<FRHITexture>() : device_->RegisterExternalTexture(desc,hdrInput.identity);
    auto* input=inputResource ? inputResource : external.get();
    auto commands=device_->CreateCommandList();
    auto* map=device_->GlobalShaderMap();
    if (!input || !commands || !map) { if (diagnostic) *diagnostic="Hybrid presentation resources unavailable"; return false; }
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
    FRHIGraphicsPipeline* pipeline=&shader.Pipeline();
    if (target && target->Desc().format == ERHIPixelFormat::BGRA8) {
        auto desc=FPresentShader::Description(); desc.colorFormats={ERHIPixelFormat::BGRA8};
        pipeline=device_->GetOrCreatePipeline(desc,error);
        if (!pipeline) { if (diagnostic) *diagnostic=error; return false; }
    }
    commands->BeginRenderPass(pass);
    if (pipeline == &shader.Pipeline()) commands->SetPipeline(shader.Pipeline());
    else commands->SetPipeline(*pipeline);
    FPresentShader::FParameters params; params.uHDRInput=input; params.uExposureEV=quality.exposureEV; params.uDepthView=quality.depthView ? 1 : 0;
    commands->SetParameters(*pipeline,&params,shader.Layout()); commands->Draw(3); commands->EndRenderPass();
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
    device_ = nullptr;
    width_ = height_ = 0;
    contextGeneration_ = 0;
}
