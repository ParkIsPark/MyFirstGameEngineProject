#include "URayEffectsReconstruction.h"
#include "FRenderQuality.h"
#include "FRenderTarget.h"
#include "UHardwareGBuffer.h"
#include "FRHIDevice.h"
#include "FRHICommandList.h"
#include "FGlobalShaderMap.h"
#include "FRayReconstructionShaders.h"
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include "FOpenGLDevice.h"
#include "OpenGL/FOpenGLReconstructionState.h"
#endif

URayEffectsReconstruction::URayEffectsReconstruction() = default;
URayEffectsReconstruction::~URayEffectsReconstruction() noexcept { Shutdown(); }

bool URayEffectsReconstruction::EnsureResources(int width,int height,std::uint64_t generation,FRHIDevice& device,std::string* diagnostic)
{
    if(width<=0 || height<=0 || !device.IsContextActive() || device.ContextGeneration()!=generation) {
        if(diagnostic) *diagnostic="Ray reconstruction rejected invalid dimensions or context"; return false;
    }
    if(device_==&device && contextGeneration_==generation && width_==width && height_==height && shadowHistory_[0]) return true;
    FRHITextureDesc desc; desc.width=width; desc.height=height; desc.format=ERHIPixelFormat::RGBA16F; desc.renderTarget=true;
    std::unique_ptr<FRHITexture> textures[8];
    for(auto& texture:textures) {
        texture=device.CreateTexture(desc);
        if(!texture) {
            for(auto& allocated:textures) if(allocated) { allocated.reset(); ++stats_.releasedResources; }
            if(diagnostic) *diagnostic="Ray reconstruction texture allocation failed"; return false;
        }
        ++stats_.resourceAllocations;
    }
    DeleteCurrentResources();
    for(int i=0;i<2;++i) {shadowHistory_[i]=std::move(textures[i]); giHistory_[i]=std::move(textures[2+i]);}
    for(int i=0;i<4;++i) scratch_[i]=std::move(textures[4+i]);
    device_=&device; width_=width; height_=height; contextGeneration_=generation; historyValid_=false;
    stats_.ownedTextures=8; stats_.ownedFramebuffers=0; if(diagnostic) diagnostic->clear(); return true;
}

bool URayEffectsReconstruction::Reconstruct(const UHardwareGBuffer& gbuffer,const FRayEffectOutputs& raw,const FTemporalFrame& frame,const FRenderQuality& quality,std::uint64_t generation,FRayEffectOutputs& out,std::string* diagnostic)
{
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
    FState restore;
    if(!legacyDevice_ || legacyDevice_->ContextGeneration()!=generation) {
        Shutdown(); legacyDevice_=std::make_unique<FOpenGLDevice>(generation);
    }
    auto commands=legacyDevice_->CreateCommandList();
    if(!commands) {if(diagnostic) *diagnostic="Ray reconstruction command list unavailable"; return false;}
    return Reconstruct(gbuffer,raw,frame,quality,generation,out,*legacyDevice_,*commands,diagnostic);
#else
    (void)gbuffer; (void)raw; (void)frame; (void)quality; (void)generation; (void)out;
    if (diagnostic) *diagnostic="OpenGL RHI not built";
    return false;
#endif
}

bool URayEffectsReconstruction::Reconstruct(const UHardwareGBuffer& gbuffer,const FRayEffectOutputs& raw,const FTemporalFrame& frame,const FRenderQuality& quality,std::uint64_t generation,FRayEffectOutputs& out,FRHIDevice& device,FRHICommandList& commands,std::string* diagnostic)
{
    out={}; const int width=gbuffer.Width(),height=gbuffer.Height();
    const auto valid=[&](FRHITexture* resource,const std::optional<FRenderOutputView>& view) {
        if(resource) return resource->Desc().width==width && resource->Desc().height==height;
        return !view || (view->valid && view->identity && view->width==width && view->height==height);
    };
    if(!gbuffer.IsComplete() || gbuffer.ContextGeneration()!=generation || !valid(raw.shadowMaskResource,raw.shadowMaskTarget) ||
       !valid(raw.globalIlluminationResource,raw.globalIlluminationTarget) || !valid(raw.opticalContributionResource,raw.opticalContributionTarget)) {
        if(diagnostic) *diagnostic="Ray reconstruction rejected invalid inputs"; return false;
    }
    const bool hasShadow=raw.shadowMaskResource || raw.shadowMaskTarget;
    const bool hasGI=raw.globalIlluminationResource || raw.globalIlluminationTarget;
    const bool hasGlass = raw.accumulateOptics && raw.opticalContributionResource;
    if(!hasShadow && !hasGI && !hasGlass) {out=raw; if(diagnostic) diagnostic->clear(); return true;}
    if (failNextReconstructionForTesting_) {
        failNextReconstructionForTesting_ = false;
        if (diagnostic) *diagnostic = "Injected ray reconstruction failure";
        return false;
    }
    if(!EnsureResources(width,height,generation,device,diagnostic)) return false;
    auto* map=device.GlobalShaderMap(); std::string error;
    if(!map || !map->Init(device,error)) {if(diagnostic) *diagnostic=error; return false;}
    TShaderRef<FRayAccumulateShader> accumulateShader(*map,0,&error);
    if(!accumulateShader) {if(diagnostic) *diagnostic=error; return false;}
    TShaderRef<FRayFilterShader> filterShader(*map,0,&error);
    if(!filterShader) {if(diagnostic) *diagnostic=error; return false;}
    FRHITextureDesc externalDesc; externalDesc.width=width; externalDesc.height=height; externalDesc.format=ERHIPixelFormat::RGBA16F;
    if (hasGlass && !opticalHistory_[0]) {
        auto desc = externalDesc;
        desc.renderTarget = true;
        auto first = device.CreateTexture(desc);
        auto second = device.CreateTexture(desc);
        if (!first || !second) {
            if (diagnostic) *diagnostic = "Glass history texture allocation failed";
            return false;
        }
        opticalHistory_[0] = std::move(first);
        opticalHistory_[1] = std::move(second);
        stats_.ownedTextures += 2;
        stats_.resourceAllocations += 2;
        historyValid_ = false;
    }
    auto shadowExternal=hasShadow && !raw.shadowMaskResource ? device.RegisterExternalTexture(externalDesc,raw.shadowMaskTarget->identity) : nullptr;
    auto giExternal=hasGI && !raw.globalIlluminationResource ? device.RegisterExternalTexture(externalDesc,raw.globalIlluminationTarget->identity) : nullptr;
    auto* shadow=raw.shadowMaskResource ? raw.shadowMaskResource : shadowExternal.get();
    auto* gi=raw.globalIlluminationResource ? raw.globalIlluminationResource : giExternal.get();
    if((hasShadow && !shadow) || (hasGI && !gi)) {if(diagnostic) *diagnostic="Ray reconstruction texture registration failed"; return false;}
    if(raw.shadowMaskResource) commands.Transition(*shadow,ERHIAccess::ShaderWrite,ERHIAccess::ShaderRead);
    if(raw.globalIlluminationResource) commands.Transition(*gi,ERHIAccess::ShaderWrite,ERHIAccess::ShaderRead);
    const bool reset=frame.reset || !historyValid_;
    auto pass=[&](FRHITexture& target,ERHILoadOp load) {
        FRHIRenderPassDesc desc; desc.width=width; desc.height=height; desc.colors={{&target,load}};
        commands.BeginRenderPass(desc);
    };
    if(reset) for(FRHITexture* texture:{shadowHistory_[0].get(),shadowHistory_[1].get(),giHistory_[0].get(),giHistory_[1].get(),
            opticalHistory_[0].get(),opticalHistory_[1].get()}) {
        if (!texture) continue;
        pass(*texture,ERHILoadOp::Clear); commands.EndRenderPass();
        commands.Transition(*texture,ERHIAccess::RenderTarget,ERHIAccess::ShaderRead);
    }
    const unsigned write=TemporalHistorySlot(frame),read=1u-write;
    auto accumulate=[&](FRHITexture& current,FRHITexture& previous,FRHITexture& target, bool optics=false) {
        FRayAccumulateShader::FParameters params; params.uCurrent=&current; params.uHistory=&previous;
        params.uCurrentWeight=TemporalCurrentWeight(frame,quality.temporalFrames); params.uReset=reset ? 1 : 0;
        params.uPositionCoverage = gbuffer.TextureResource(EHardwareGBufferSemantic::PositionCoverage);
        params.uShadingNormal = gbuffer.TextureResource(EHardwareGBufferSemantic::ShadingNormal);
        params.uIdentity = gbuffer.TextureResource(EHardwareGBufferSemantic::Identity);
        const auto& prev = frame.previous;
        params.uReproject = !optics && !reset && prev.HasSurface();
        if (optics) {
            params.uReset = reset || frame.opticsFrameIndex == 0;
            const unsigned cap = static_cast<unsigned>((std::max)(1,quality.temporalFrames));
            params.uCurrentWeight = 1.f / float(1u + (std::min)(frame.opticsFrameIndex, cap - 1u));
        }
        params.uPrevViewProj = prev.viewProj;
        params.uPrevDepth = prev.depth ? prev.depth : gbuffer.DepthTexture();
        params.uPrevNormal = prev.normal ? prev.normal : params.uShadingNormal;
        params.uPrevIdentity = prev.identity ? prev.identity : params.uIdentity;
        pass(target,ERHILoadOp::DontCare); commands.SetPipeline(accumulateShader.Pipeline());
        commands.SetParameters(accumulateShader.Pipeline(),&params,accumulateShader.Layout()); commands.Draw(3); commands.EndRenderPass();
        commands.Transition(target,ERHIAccess::RenderTarget,ERHIAccess::ShaderRead); ++stats_.reconstructionPasses;
    };
    auto filter=[&](FRHITexture& input,FRHITexture& target,int step,int x,int y,bool atrous) {
        FRayFilterShader::FParameters params; params.uInput=&input; params.uDepth=gbuffer.DepthTexture();
        params.uGeometricNormal=gbuffer.TextureResource(EHardwareGBufferSemantic::GeometricNormal);
        params.uIdentity=gbuffer.TextureResource(EHardwareGBufferSemantic::Identity);
        params.uDirection=glm::ivec2(x,y); params.uStep=step; params.uAtrous=atrous ? 1 : 0;
        pass(target,ERHILoadOp::DontCare); commands.SetPipeline(filterShader.Pipeline());
        commands.SetParameters(filterShader.Pipeline(),&params,filterShader.Layout()); commands.Draw(3); commands.EndRenderPass();
        commands.Transition(target,ERHIAccess::RenderTarget,ERHIAccess::ShaderRead); ++stats_.reconstructionPasses;
    };
    if(hasShadow) {
        accumulate(*shadow,*shadowHistory_[read],*shadowHistory_[write]);
        filter(*shadowHistory_[write],*scratch_[0],1,1,0,false); filter(*scratch_[0],*scratch_[1],2,0,1,false);
        out.shadowMaskResource=scratch_[1].get();
        out.shadowMaskTarget=FRenderOutputView{scratch_[1]->NativeHandle(),width,height,true};
    }
    if(hasGI) {
        accumulate(*gi,*giHistory_[read],*giHistory_[write]);
        filter(*giHistory_[write],*scratch_[2],1,0,0,true); filter(*scratch_[2],*scratch_[3],2,0,0,true); filter(*scratch_[3],*scratch_[2],4,0,0,true);
        out.globalIlluminationResource=scratch_[2].get();
        out.globalIlluminationTarget=FRenderOutputView{scratch_[2]->NativeHandle(),width,height,true};
    }
    if (hasGlass) {
        // The backend already transitions optics for sampling. Accumulate without
        // a spatial filter to preserve sharp silhouettes and smooth reflections.
        accumulate(*raw.opticalContributionResource, *opticalHistory_[read], *opticalHistory_[write], true);
        out.opticalContributionResource = opticalHistory_[write].get();
        out.opticalContributionTarget = FRenderOutputView{out.opticalContributionResource->ResourceId(),width,height,true};
    } else {
        out.opticalContributionResource=raw.opticalContributionResource;
        out.opticalContributionTarget=raw.opticalContributionTarget;
    }
    if(!commands.CheckError("Ray reconstruction",error)) {Reset(); if(diagnostic) *diagnostic=error; return false;}
    historyValid_=true; if(diagnostic) diagnostic->clear(); return true;
}

void URayEffectsReconstruction::Reset() noexcept {historyValid_=false;}
void URayEffectsReconstruction::Shutdown() noexcept {DeleteCurrentResources(); legacyDevice_.reset();}
void URayEffectsReconstruction::DeleteCurrentResources() noexcept
{
    const bool active=device_ && device_->IsContextActive() && device_->ContextGeneration()==contextGeneration_;
    for(auto& texture:shadowHistory_) if(texture) {texture.reset(); if(active) ++stats_.releasedResources;}
    for(auto& texture:giHistory_) if(texture) {texture.reset(); if(active) ++stats_.releasedResources;}
    for(auto& texture:opticalHistory_) if(texture) {texture.reset(); if(active) ++stats_.releasedResources;}
    for(auto& texture:scratch_) if(texture) {texture.reset(); if(active) ++stats_.releasedResources;}
    ForgetCurrentResources();
}
void URayEffectsReconstruction::ForgetCurrentResources() noexcept
{
    device_=nullptr; width_=height_=0; contextGeneration_=0; historyValid_=false;
    stats_.ownedTextures=0; stats_.ownedFramebuffers=0;
}
