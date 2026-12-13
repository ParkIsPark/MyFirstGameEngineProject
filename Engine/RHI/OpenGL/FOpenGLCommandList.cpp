#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include "FOpenGLCommandList.h"
#include "FOpenGLDevice.h"
#include "FOpenGLPipeline.h"
#include "FRenderTarget.h"
#include <GL/glew.h>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <sstream>
#include <vector>

FOpenGLCommandList::FOpenGLCommandList(std::uint64_t generation) : FOpenGLCommandList(generation,std::make_shared<FOpenGLFramebufferCache>(generation)) {}
FOpenGLCommandList::FOpenGLCommandList(std::uint64_t generation, std::shared_ptr<FOpenGLFramebufferCache> cache) : generation_(generation), framebufferCache_(std::move(cache))
{
    glGenVertexArrays(1, &vao_);
}
FOpenGLCommandList::~FOpenGLCommandList()
{
    if (generation_ && generation_ == ActiveRenderTargetContextGeneration()) {
        EndRenderPass();
        if (vao_) glDeleteVertexArrays(1, &vao_);
    }
}
void FOpenGLCommandList::BeginRenderPass(const FRHIRenderPassDesc& pass)
{
    bool attached=!pass.colors.empty() || pass.depth.texture;
    if (attached && !pass.framebuffer) {
        const unsigned framebuffer=framebufferCache_->Acquire(pass);
        if (!framebuffer) { error_="incomplete render pass framebuffer"; return; }
        glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);
    } else {
        glBindFramebuffer(GL_FRAMEBUFFER,pass.framebuffer);
        if (!attached && !pass.framebuffer) glDrawBuffer(GL_BACK);
        if (attached) {
            if (pass.colors.size()>8) { error_="too many color attachments"; return; }
            GLenum buffers[8] = {};
            for (unsigned i=0;i<pass.colors.size();++i) {
                auto* tex=pass.colors[i].texture;
                glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0+i,GL_TEXTURE_2D,tex ? tex->NativeHandle() : 0,0);
                buffers[i]=tex ? GL_COLOR_ATTACHMENT0+i : GL_NONE;
            }
            const GLenum depthTarget=pass.depth.texture && pass.depth.texture->Desc().cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X+pass.depth.cubeFace : GL_TEXTURE_2D;
            glFramebufferTexture2D(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,depthTarget,pass.depth.texture ? pass.depth.texture->NativeHandle() : 0,0);
            if (pass.colors.empty()) { glDrawBuffer(GL_NONE); glReadBuffer(GL_NONE); }
            else glDrawBuffers(static_cast<GLsizei>(pass.colors.size()),buffers);
            if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) error_="incomplete render pass framebuffer";
        }
    }
    glViewport(pass.x,pass.y,pass.width,pass.height);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_RASTERIZER_DISCARD);
    glDisable(GL_FRAMEBUFFER_SRGB);
    glDisable(GL_DITHER);
    for (unsigned i=0;i<pass.colors.size();++i) {
        const auto& c=pass.colors[i]; if (c.load != ERHILoadOp::Clear || !c.texture) continue;
        glColorMaski(i,GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
        if (c.texture->Desc().format == ERHIPixelFormat::RG32UI) glClearBufferuiv(GL_COLOR,i,c.clearUnsigned.data());
        else glClearBufferfv(GL_COLOR,i,c.clear.data());
    }
    if (pass.depth.texture && pass.depth.load==ERHILoadOp::Clear) { glDepthMask(GL_TRUE); glClearBufferfv(GL_DEPTH,0,&pass.depth.clearDepth); }
}
void FOpenGLCommandList::EndRenderPass() {
    if (!arrayBound_) return;
    if (previousSlot_ && previousSize_ > 0)
        glBindBufferRange(GL_UNIFORM_BUFFER,0,previousSlot_,static_cast<GLintptr>(previousStart_),static_cast<GLsizeiptr>(previousSize_));
    else
        glBindBufferBase(GL_UNIFORM_BUFFER,0,previousSlot_);
    glBindBuffer(GL_UNIFORM_BUFFER,previousUniform_);
    arrayBound_ = false;
}
void FOpenGLCommandList::SetCullMode(ERHICullMode mode) {
    if (mode == ERHICullMode::Back) { glEnable(GL_CULL_FACE); glCullFace(GL_BACK); }
    else glDisable(GL_CULL_FACE);
}
void FOpenGLCommandList::SetPipeline(FRHIGraphicsPipeline& pipeline)
{
    auto* p=dynamic_cast<FOpenGLPipeline*>(&pipeline); if (!p || p->generation!=generation_) { error_="invalid pipeline"; return; }
    arrayBuffer_ = p->arrayBuffer;
    const auto& d=p->desc; glUseProgram(p->program);
    patches_ = d.patchControlPoints != 0;
    if (patches_) glPatchParameteri(GL_PATCH_VERTICES, d.patchControlPoints);
    if(d.depthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    glDepthFunc(d.depthCompare==ERHIDepthCompare::Equal ? GL_EQUAL : d.depthCompare==ERHIDepthCompare::Always ? GL_ALWAYS : GL_LESS);
    glDepthMask(d.depthWrite ? GL_TRUE : GL_FALSE); glDepthRange(0.0,1.0);
    if (d.cullMode==ERHICullMode::Back) { glEnable(GL_CULL_FACE); glCullFace(GL_BACK); } else glDisable(GL_CULL_FACE);
    glFrontFace(d.frontFace==ERHIFrontFace::CCW ? GL_CCW : GL_CW);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_RASTERIZER_DISCARD); glDisable(GL_STENCIL_TEST);
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE); glDisable(GL_SAMPLE_COVERAGE); glDisable(GL_FRAMEBUFFER_SRGB); glDisable(GL_DITHER);
    glDisable(GL_PRIMITIVE_RESTART); glDisable(GL_DEPTH_CLAMP); glDisable(GL_POLYGON_OFFSET_FILL);
    glPolygonMode(GL_FRONT_AND_BACK,d.polygonMode==ERHIPolygonMode::Line ? GL_LINE : GL_FILL);
    if (d.blendMode != ERHIBlendMode::None) state_.SetBlendMode(d.blendMode, static_cast<unsigned>(d.colorFormats.size()));
    for(unsigned i=0;i<8;++i) { if(d.blendMode != ERHIBlendMode::None) glEnablei(GL_BLEND,i); else glDisablei(GL_BLEND,i); auto mask=d.colorWriteMask[i]; glColorMaski(i,mask&1 ? GL_TRUE:GL_FALSE,mask&2 ? GL_TRUE:GL_FALSE,mask&4 ? GL_TRUE:GL_FALSE,mask&8 ? GL_TRUE:GL_FALSE); }
    glBindVertexArray(vao_);
}
void FOpenGLCommandList::SetVertexInput(const FRHIBuffer& vertices, const FRHIVertexLayout& layout, const FRHIBuffer* indices)
{
    glBindVertexArray(vao_); glBindBuffer(GL_ARRAY_BUFFER,vertices.NativeHandle()); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,indices ? indices->NativeHandle() : 0);
    GLint max=0; glGetIntegerv(GL_MAX_VERTEX_ATTRIBS,&max); for(GLint i=0;i<max;++i) { glDisableVertexAttribArray(i); glVertexAttribDivisor(i,0); }
    instanceAttributes_.clear();
    for(const auto& a:layout.attributes) { GLenum type=a.type==ERHIAttributeType::UnsignedInt ? GL_UNSIGNED_INT : a.type==ERHIAttributeType::UnsignedByte ? GL_UNSIGNED_BYTE : GL_FLOAT;
        glEnableVertexAttribArray(a.location);
        if (a.integer) glVertexAttribIPointer(a.location,a.components,type,static_cast<GLsizei>(layout.stride),reinterpret_cast<const void*>(a.offset));
        else glVertexAttribPointer(a.location,a.components,type,a.normalized?GL_TRUE:GL_FALSE,static_cast<GLsizei>(layout.stride),reinterpret_cast<const void*>(a.offset));
        glVertexAttribDivisor(a.location,a.divisor); }
}
void FOpenGLCommandList::SetInstanceInput(FRHIBuffer& instances, const FRHIVertexLayout& layout, std::uint32_t firstInstanceByteOffset)
{
    glBindVertexArray(vao_);
    for (unsigned location:instanceAttributes_) { glDisableVertexAttribArray(location); glVertexAttribDivisor(location,0); }
    instanceAttributes_.clear();
    glBindBuffer(GL_ARRAY_BUFFER,instances.NativeHandle());
    for (const auto& a:layout.attributes) {
        const GLenum type=a.type==ERHIAttributeType::UnsignedInt ? GL_UNSIGNED_INT : a.type==ERHIAttributeType::UnsignedByte ? GL_UNSIGNED_BYTE : GL_FLOAT;
        const auto offset=static_cast<std::size_t>(firstInstanceByteOffset)+a.offset;
        glEnableVertexAttribArray(a.location);
        if (a.integer) glVertexAttribIPointer(a.location,a.components,type,static_cast<GLsizei>(layout.stride),reinterpret_cast<const void*>(offset));
        else glVertexAttribPointer(a.location,a.components,type,a.normalized?GL_TRUE:GL_FALSE,static_cast<GLsizei>(layout.stride),reinterpret_cast<const void*>(offset));
        glVertexAttribDivisor(a.location,a.divisor); instanceAttributes_.push_back(a.location);
    }
}
void FOpenGLCommandList::SetTexture(unsigned slot, const FRHITexture& texture) { glActiveTexture(GL_TEXTURE0+slot); glBindTexture(texture.Desc().cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D,texture.NativeHandle()); glBindSampler(slot,0); }
void FOpenGLCommandList::SetUniform(int l,int v) { glUniform1i(l,v); }
void FOpenGLCommandList::SetUniform(int l,unsigned v) { glUniform1ui(l,v); }
void FOpenGLCommandList::SetUniform(int l,float v) { glUniform1f(l,v); }
void FOpenGLCommandList::SetUniform(int l,const glm::vec2& v) { glUniform2fv(l,1,glm::value_ptr(v)); }
void FOpenGLCommandList::SetUniform(int l,const glm::ivec2& v) { glUniform2iv(l,1,glm::value_ptr(v)); }
void FOpenGLCommandList::SetUniform(int l,const glm::vec3& v) { glUniform3fv(l,1,glm::value_ptr(v)); }
void FOpenGLCommandList::SetUniform(int l,const glm::vec4& v) { glUniform4fv(l,1,glm::value_ptr(v)); }
void FOpenGLCommandList::SetUniform(int l,const glm::mat3& v) { glUniformMatrix3fv(l,1,GL_FALSE,glm::value_ptr(v)); }
void FOpenGLCommandList::SetUniform(int l,const glm::mat4& v) { glUniformMatrix4fv(l,1,GL_FALSE,glm::value_ptr(v)); }
void FOpenGLCommandList::SetUniformArray(int l,const glm::vec3* v,std::uint32_t n) {
    if (!n || !v) return;
    if (l != FOpenGLPipeline::BlockArrayLocation) {
        static_assert(sizeof(glm::vec3) == 3*sizeof(float), "GL uniform arrays require packed vec3");
        glUniform3fv(l,n,glm::value_ptr(*v));
        return;
    }
    if (!arrayBuffer_) { error_ = "missing GL uniform array buffer"; return; }
    if (!arrayBound_) {
        glGetIntegerv(GL_UNIFORM_BUFFER_BINDING,&previousUniform_);
        glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING,0,&previousSlot_);
        glGetInteger64i_v(GL_UNIFORM_BUFFER_START,0,&previousStart_);
        glGetInteger64i_v(GL_UNIFORM_BUFFER_SIZE,0,&previousSize_);
        arrayBound_ = true;
    }
    glBindBufferBase(GL_UNIFORM_BUFFER,0,arrayBuffer_);
    auto* dst = static_cast<float*>(glMapBufferRange(GL_UNIFORM_BUFFER,0,n*16,
        GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT));
    if (!dst) { error_ = "GL uniform array map failed"; return; }
    for (std::uint32_t i=0; i<n; ++i) {
        dst[4*i]=v[i].x; dst[4*i+1]=v[i].y; dst[4*i+2]=v[i].z; dst[4*i+3]=0.f;
    }
    if (!glUnmapBuffer(GL_UNIFORM_BUFFER)) error_ = "GL uniform array upload failed";
}
void FOpenGLCommandList::DrawIndexed(std::uint32_t n,std::uint32_t first) { glDrawElements(patches_ ? GL_PATCHES : GL_TRIANGLES,n,GL_UNSIGNED_INT,reinterpret_cast<const void*>(static_cast<std::size_t>(first)*sizeof(std::uint32_t))); }
void FOpenGLCommandList::DrawIndexedInstanced(std::uint32_t n,std::uint32_t first,std::uint32_t instances) { glDrawElementsInstanced(patches_ ? GL_PATCHES : GL_TRIANGLES,n,GL_UNSIGNED_INT,reinterpret_cast<const void*>(static_cast<std::size_t>(first)*sizeof(std::uint32_t)),instances); }
void FOpenGLCommandList::Draw(std::uint32_t n) { glBindVertexArray(vao_); glDrawArrays(patches_ ? GL_PATCHES : GL_TRIANGLES,0,n); }
bool FOpenGLCommandList::CheckError(const char* scope,std::string& diagnostic)
{
    GLenum e=glGetError(); if(e==GL_NO_ERROR && error_.empty()) { diagnostic.clear(); return true; }
    std::ostringstream out; out << (scope?scope:"RHI") << ": " << error_; if(e!=GL_NO_ERROR) out << " GL error 0x" << std::hex << e; diagnostic=out.str(); error_.clear();
    for(int i=0;i<15 && glGetError()!=GL_NO_ERROR;++i) {} return false;
}

#endif // ENGINE_WITH_GL
