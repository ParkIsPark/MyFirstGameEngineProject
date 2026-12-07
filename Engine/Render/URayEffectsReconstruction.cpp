#include "URayEffectsReconstruction.h"
#include "FRenderQuality.h"
#include "FRenderTarget.h"
#include "UHardwareGBuffer.h"
#include "FRHIDevice.h"
#include "FRHICommandList.h"
#include "FGlobalShaderMap.h"
#include "FRayReconstructionShaders.h"
#include "FOpenGLDevice.h"
#include <GL/glew.h>

namespace {
constexpr int TextureUnits = 4;
constexpr int DrawBuffers = 8;

struct FState
{
    GLint drawFbo=0,readFbo=0,viewport[4]={},program=0,vao=0,active=GL_TEXTURE0;
    GLint textures[TextureUnits]={},samplers[TextureUnits]={},drawBuffers[DrawBuffers]={};
    GLint unpackAlignment=4,unpackRowLength=0,unpackImageHeight=0;
    GLint unpackSkipPixels=0,unpackSkipRows=0,unpackSkipImages=0;
    GLboolean depthMask=GL_TRUE,depth=GL_FALSE,cull=GL_FALSE,scissor=GL_FALSE,srgb=GL_FALSE;
    GLint depthFunction=GL_LESS,frontFace=GL_CCW,scissorBox[4]={},polygonMode[2]={GL_FILL,GL_FILL};
    GLdouble depthRange[2]={0.0,1.0};
    GLboolean rasterizerDiscard=GL_FALSE,stencil=GL_FALSE,sampleAlpha=GL_FALSE;
    GLboolean sampleCoverage=GL_FALSE,dither=GL_FALSE,primitiveRestart=GL_FALSE;
    GLboolean depthClamp=GL_FALSE,polygonOffset=GL_FALSE;
    GLboolean blend[DrawBuffers]={},colorMask[DrawBuffers][4]={};
    FState()
    {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&drawFbo); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&readFbo);
        glGetIntegerv(GL_VIEWPORT,viewport); glGetIntegerv(GL_CURRENT_PROGRAM,&program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao); glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        glGetIntegerv(GL_UNPACK_ALIGNMENT,&unpackAlignment);glGetIntegerv(GL_UNPACK_ROW_LENGTH,&unpackRowLength);glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT,&unpackImageHeight);glGetIntegerv(GL_UNPACK_SKIP_PIXELS,&unpackSkipPixels);glGetIntegerv(GL_UNPACK_SKIP_ROWS,&unpackSkipRows);glGetIntegerv(GL_UNPACK_SKIP_IMAGES,&unpackSkipImages);
        for(int i=0;i<DrawBuffers;++i){glGetIntegerv(GL_DRAW_BUFFER0+i,&drawBuffers[i]);blend[i]=glIsEnabledi(GL_BLEND,i);glGetBooleani_v(GL_COLOR_WRITEMASK,i,colorMask[i]);}
        for(int i=0;i<TextureUnits;++i){glActiveTexture(GL_TEXTURE0+i);glGetIntegerv(GL_TEXTURE_BINDING_2D,&textures[i]);glGetIntegeri_v(GL_SAMPLER_BINDING,i,&samplers[i]);}
        glActiveTexture(active);glGetBooleanv(GL_DEPTH_WRITEMASK,&depthMask);depth=glIsEnabled(GL_DEPTH_TEST);cull=glIsEnabled(GL_CULL_FACE);scissor=glIsEnabled(GL_SCISSOR_TEST);srgb=glIsEnabled(GL_FRAMEBUFFER_SRGB);
        glGetIntegerv(GL_DEPTH_FUNC,&depthFunction);glGetIntegerv(GL_FRONT_FACE,&frontFace);glGetIntegerv(GL_SCISSOR_BOX,scissorBox);glGetIntegerv(GL_POLYGON_MODE,polygonMode);glGetDoublev(GL_DEPTH_RANGE,depthRange);
        rasterizerDiscard=glIsEnabled(GL_RASTERIZER_DISCARD);stencil=glIsEnabled(GL_STENCIL_TEST);sampleAlpha=glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);sampleCoverage=glIsEnabled(GL_SAMPLE_COVERAGE);dither=glIsEnabled(GL_DITHER);primitiveRestart=glIsEnabled(GL_PRIMITIVE_RESTART);depthClamp=glIsEnabled(GL_DEPTH_CLAMP);polygonOffset=glIsEnabled(GL_POLYGON_OFFSET_FILL);
    }
    ~FState()
    {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,drawFbo);glBindFramebuffer(GL_READ_FRAMEBUFFER,readFbo);
        if(drawFbo==0)glDrawBuffer(drawBuffers[0]);else{GLenum b[DrawBuffers];for(int i=0;i<DrawBuffers;++i)b[i]=drawBuffers[i];glDrawBuffers(DrawBuffers,b);}
        glViewport(viewport[0],viewport[1],viewport[2],viewport[3]);glUseProgram(program);glBindVertexArray(vao);
        for(int i=0;i<TextureUnits;++i){glActiveTexture(GL_TEXTURE0+i);glBindTexture(GL_TEXTURE_2D,textures[i]);glBindSampler(i,samplers[i]);}
        glActiveTexture(active);if(depth)glEnable(GL_DEPTH_TEST);else glDisable(GL_DEPTH_TEST);glDepthMask(depthMask);
        glPixelStorei(GL_UNPACK_ALIGNMENT,unpackAlignment);glPixelStorei(GL_UNPACK_ROW_LENGTH,unpackRowLength);glPixelStorei(GL_UNPACK_IMAGE_HEIGHT,unpackImageHeight);glPixelStorei(GL_UNPACK_SKIP_PIXELS,unpackSkipPixels);glPixelStorei(GL_UNPACK_SKIP_ROWS,unpackSkipRows);glPixelStorei(GL_UNPACK_SKIP_IMAGES,unpackSkipImages);
        if(cull)glEnable(GL_CULL_FACE);else glDisable(GL_CULL_FACE);if(scissor)glEnable(GL_SCISSOR_TEST);else glDisable(GL_SCISSOR_TEST);if(srgb)glEnable(GL_FRAMEBUFFER_SRGB);else glDisable(GL_FRAMEBUFFER_SRGB);
        if(rasterizerDiscard)glEnable(GL_RASTERIZER_DISCARD);else glDisable(GL_RASTERIZER_DISCARD);if(stencil)glEnable(GL_STENCIL_TEST);else glDisable(GL_STENCIL_TEST);if(sampleAlpha)glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);else glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);if(sampleCoverage)glEnable(GL_SAMPLE_COVERAGE);else glDisable(GL_SAMPLE_COVERAGE);if(dither)glEnable(GL_DITHER);else glDisable(GL_DITHER);if(primitiveRestart)glEnable(GL_PRIMITIVE_RESTART);else glDisable(GL_PRIMITIVE_RESTART);if(depthClamp)glEnable(GL_DEPTH_CLAMP);else glDisable(GL_DEPTH_CLAMP);if(polygonOffset)glEnable(GL_POLYGON_OFFSET_FILL);else glDisable(GL_POLYGON_OFFSET_FILL);
        glDepthFunc(depthFunction);glDepthRange(depthRange[0],depthRange[1]);glScissor(scissorBox[0],scissorBox[1],scissorBox[2],scissorBox[3]);glPolygonMode(GL_FRONT,polygonMode[0]);glPolygonMode(GL_BACK,polygonMode[1]);glFrontFace(frontFace);
        for(int i=0;i<DrawBuffers;++i){if(blend[i])glEnablei(GL_BLEND,i);else glDisablei(GL_BLEND,i);glColorMaski(i,colorMask[i][0],colorMask[i][1],colorMask[i][2],colorMask[i][3]);}
    }
};


}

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
    FState restore;
    if(!legacyDevice_ || legacyDevice_->ContextGeneration()!=generation) {
        Shutdown(); legacyDevice_=std::make_unique<FOpenGLDevice>(generation);
    }
    auto commands=legacyDevice_->CreateCommandList();
    if(!commands) {if(diagnostic) *diagnostic="Ray reconstruction command list unavailable"; return false;}
    return Reconstruct(gbuffer,raw,frame,quality,generation,out,*legacyDevice_,*commands,diagnostic);
}

bool URayEffectsReconstruction::Reconstruct(const UHardwareGBuffer& gbuffer,const FRayEffectOutputs& raw,const FTemporalFrame& frame,const FRenderQuality& quality,std::uint64_t generation,FRayEffectOutputs& out,FRHIDevice& device,FRHICommandList& commands,std::string* diagnostic)
{
    out={}; const int width=gbuffer.Width(),height=gbuffer.Height();
    const auto valid=[&](FRHITexture* resource,const std::optional<FRenderOutputView>& view) {
        if(resource) return resource->Desc().width==width && resource->Desc().height==height;
        return !view || (view->valid && view->identity && view->width==width && view->height==height);
    };
    if(!gbuffer.IsComplete() || gbuffer.ContextGeneration()!=generation || !valid(raw.shadowedDirectResource,raw.shadowedDirectTarget) ||
       !valid(raw.globalIlluminationResource,raw.globalIlluminationTarget) || !valid(raw.opticalContributionResource,raw.opticalContributionTarget)) {
        if(diagnostic) *diagnostic="Ray reconstruction rejected invalid inputs"; return false;
    }
    const bool hasShadow=raw.shadowedDirectResource || raw.shadowedDirectTarget;
    const bool hasGI=raw.globalIlluminationResource || raw.globalIlluminationTarget;
    if(!hasShadow && !hasGI) {out=raw; if(diagnostic) diagnostic->clear(); return true;}
    if(!EnsureResources(width,height,generation,device,diagnostic)) return false;
    auto* map=device.GlobalShaderMap(); std::string error;
    if(!map || !map->Init(device,error)) {if(diagnostic) *diagnostic=error; return false;}
    TShaderRef<FRayAccumulateShader> accumulateShader(*map,0,&error);
    if(!accumulateShader) {if(diagnostic) *diagnostic=error; return false;}
    TShaderRef<FRayFilterShader> filterShader(*map,0,&error);
    if(!filterShader) {if(diagnostic) *diagnostic=error; return false;}
    FRHITextureDesc externalDesc; externalDesc.width=width; externalDesc.height=height; externalDesc.format=ERHIPixelFormat::RGBA16F;
    auto shadowExternal=hasShadow && !raw.shadowedDirectResource ? device.RegisterExternalTexture(externalDesc,raw.shadowedDirectTarget->identity) : nullptr;
    auto giExternal=hasGI && !raw.globalIlluminationResource ? device.RegisterExternalTexture(externalDesc,raw.globalIlluminationTarget->identity) : nullptr;
    auto* shadow=raw.shadowedDirectResource ? raw.shadowedDirectResource : shadowExternal.get();
    auto* gi=raw.globalIlluminationResource ? raw.globalIlluminationResource : giExternal.get();
    if((hasShadow && !shadow) || (hasGI && !gi)) {if(diagnostic) *diagnostic="Ray reconstruction texture registration failed"; return false;}
    if(raw.shadowedDirectResource) commands.Transition(*shadow,ERHIAccess::ShaderWrite,ERHIAccess::ShaderRead);
    if(raw.globalIlluminationResource) commands.Transition(*gi,ERHIAccess::ShaderWrite,ERHIAccess::ShaderRead);
    const bool reset=frame.reset || !historyValid_;
    auto pass=[&](FRHITexture& target,ERHILoadOp load) {
        FRHIRenderPassDesc desc; desc.width=width; desc.height=height; desc.colors={{&target,load}};
        commands.BeginRenderPass(desc);
    };
    if(reset) for(FRHITexture* texture:{shadowHistory_[0].get(),shadowHistory_[1].get(),giHistory_[0].get(),giHistory_[1].get()}) {
        pass(*texture,ERHILoadOp::Clear); commands.EndRenderPass();
        commands.Transition(*texture,ERHIAccess::RenderTarget,ERHIAccess::ShaderRead);
    }
    const unsigned write=TemporalHistorySlot(frame),read=1u-write;
    auto accumulate=[&](FRHITexture& current,FRHITexture& previous,FRHITexture& target) {
        FRayAccumulateShader::FParameters params; params.uCurrent=&current; params.uHistory=&previous;
        params.uCurrentWeight=TemporalCurrentWeight(frame,quality.temporalFrames); params.uReset=reset ? 1 : 0;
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
        out.shadowedDirectResource=scratch_[1].get();
        out.shadowedDirectTarget=FRenderOutputView{scratch_[1]->NativeHandle(),width,height,true};
    }
    if(hasGI) {
        accumulate(*gi,*giHistory_[read],*giHistory_[write]);
        filter(*giHistory_[write],*scratch_[2],1,0,0,true); filter(*scratch_[2],*scratch_[3],2,0,0,true); filter(*scratch_[3],*scratch_[2],4,0,0,true);
        out.globalIlluminationResource=scratch_[2].get();
        out.globalIlluminationTarget=FRenderOutputView{scratch_[2]->NativeHandle(),width,height,true};
    }
    out.opticalContributionResource=raw.opticalContributionResource; out.opticalContributionTarget=raw.opticalContributionTarget;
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
    for(auto& texture:scratch_) if(texture) {texture.reset(); if(active) ++stats_.releasedResources;}
    ForgetCurrentResources();
}
void URayEffectsReconstruction::ForgetCurrentResources() noexcept
{
    device_=nullptr; width_=height_=0; contextGeneration_=0; historyValid_=false;
    stats_.ownedTextures=0; stats_.ownedFramebuffers=0;
}
