#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include "FOpenGLDevice.h"
#include "FOpenGLCommandList.h"
#include "FOpenGLStateScope.h"
#include "FGlobalShaderMap.h"
#include "RenderingThread.h"
#include <cassert>
#include "FOpenGLPipeline.h"
#include "FRenderTarget.h"
#include "FTextureSamplingPolicy.h"
#include "FPixelUnpackGuard.h"
#include <GL/glew.h>
#include <algorithm>
#include <cstring>
#include <iostream>
#include <sstream>
#include <utility>

namespace
{
bool EqualLayout(const FRHIVertexLayout& a, const FRHIVertexLayout& b)
{
    if (a.stride != b.stride || a.attributes.size() != b.attributes.size()) return false;
    for (std::size_t i = 0; i < a.attributes.size(); ++i) {
        const auto& x=a.attributes[i]; const auto& y=b.attributes[i];
        if (x.location!=y.location || x.components!=y.components || x.type!=y.type || x.normalized!=y.normalized || x.offset!=y.offset || x.divisor!=y.divisor || x.integer!=y.integer) return false;
    }
    return true;
}
bool Current(std::uint64_t generation) { return generation != 0 && ActiveRenderTargetContextGeneration() == generation; }
struct FFormat { GLint internal; GLenum external, type; };
FFormat Format(ERHIPixelFormat f)
{
    switch (f) {
    case ERHIPixelFormat::R8: return {GL_R8, GL_RED, GL_UNSIGNED_BYTE};
    case ERHIPixelFormat::RGB8: return {GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE};
    case ERHIPixelFormat::RGBA8: return {GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE};
    case ERHIPixelFormat::BGRA8: return {GL_RGBA8, GL_BGRA, GL_UNSIGNED_BYTE};
    case ERHIPixelFormat::SRGBA8: return {GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE};
    case ERHIPixelFormat::RGB16F: return {GL_RGB16F, GL_RGB, GL_FLOAT};
    case ERHIPixelFormat::RGBA16F: return {GL_RGBA16F, GL_RGBA, GL_FLOAT};
    case ERHIPixelFormat::RGBA32F: return {GL_RGBA32F, GL_RGBA, GL_FLOAT};
    case ERHIPixelFormat::RG32UI: return {GL_RG32UI, GL_RG_INTEGER, GL_UNSIGNED_INT};
    case ERHIPixelFormat::Depth24: return {GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT};
    }
    return {GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE};
}
bool DrainGLErrors()
{
    for (int i = 0; i < 16; ++i) if (glGetError() == GL_NO_ERROR) return true;
    return false;
}
GLint Filter(ERHITextureFilter f) { return f == ERHITextureFilter::Nearest ? GL_NEAREST : f == ERHITextureFilter::Linear ? GL_LINEAR : GL_LINEAR_MIPMAP_LINEAR; }
GLint Address(ERHITextureAddress a) { return a == ERHITextureAddress::Repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE; }
class FTexture final : public FRHITexture
{
public:
    FTexture(const FRHITextureDesc& d, GLuint n, std::uint64_t g) : FRHITexture(d), name(n), generation(g) {}
    ~FTexture() override { if (name && Current(generation)) glDeleteTextures(1, &name); }
    unsigned NativeHandle() const override { return name; }
    GLuint name; std::uint64_t generation;
};
class FBuffer final : public FRHIBuffer
{
public:
    FBuffer(GLuint n, std::size_t s, std::uint64_t g, ERHIBufferUsage u) : FRHIBuffer(s), name(n), generation(g), usage(u), capacity(s) {}
    ~FBuffer() override { if (name && Current(generation)) glDeleteBuffers(1, &name); }
    unsigned NativeHandle() const override { return name; }
    std::uint64_t ActiveContextGeneration() const noexcept override { return Current(generation) ? generation : 0; }
    void SetSize(std::size_t s) { size_ = s; }
    GLuint name; std::uint64_t generation; ERHIBufferUsage usage; std::size_t capacity;
};
GLuint Compile(GLenum stage, const char* source, std::string& diagnostic)
{
    GLuint shader = glCreateShader(stage);
    if (!shader) { diagnostic = "glCreateShader failed"; return 0; }
    glShaderSource(shader, 1, &source, nullptr); glCompileShader(shader);
    GLint ok=0; glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok) return shader;
    GLint length=0; glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
    std::string log(static_cast<std::size_t>(std::max(length,1)), '\0');
    GLsizei written=0; glGetShaderInfoLog(shader, length, &written, &log[0]); log.resize(written);
    diagnostic = "shader compile failed: " + log; glDeleteShader(shader); return 0;
}
}
FOpenGLFramebufferCache::~FOpenGLFramebufferCache() {
    if (Current(generation_)) for (const auto& entry : entries_) { GLuint name=entry.second; glDeleteFramebuffers(1,&name); }
}
void FOpenGLFramebufferCache::Invalidate(std::uint64_t resourceId) {
    watchedTextures_.erase(resourceId);
    for (auto it=entries_.begin(); it!=entries_.end();) {
        if (std::find(it->first.begin()+1,it->first.end(),resourceId)==it->first.end()) { ++it; continue; }
        if (Current(generation_)) { GLuint name=it->second; glDeleteFramebuffers(1,&name); ++releases_; }
        it=entries_.erase(it);
    }
}
unsigned FOpenGLFramebufferCache::Acquire(const FRHIRenderPassDesc& pass) {
    if (!Current(generation_) || pass.colors.size()>8) return 0;
    std::vector<std::uint64_t> key{static_cast<std::uint64_t>(pass.depth.cubeFace)};
    for (const auto& attachment:pass.colors) key.push_back(attachment.texture ? attachment.texture->ResourceId() : 0);
    key.push_back(0);
    key.push_back(pass.depth.texture ? pass.depth.texture->ResourceId() : 0);
    const auto found=entries_.find(key); if (found!=entries_.end()) return found->second;
    GLuint name=0; glGenFramebuffers(1,&name); if (!name) return 0; ++allocations_;
    glBindFramebuffer(GL_FRAMEBUFFER,name);
    GLenum draw[8]{};
    for (unsigned i=0;i<pass.colors.size();++i) {
        auto* tex=pass.colors[i].texture;
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0+i,GL_TEXTURE_2D,tex ? tex->NativeHandle() : 0,0);
        draw[i]=tex ? GL_COLOR_ATTACHMENT0+i : GL_NONE;
    }
    auto* depth=pass.depth.texture;
    const GLenum depthTarget=depth && depth->Desc().cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X+pass.depth.cubeFace : GL_TEXTURE_2D;
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,depthTarget,depth ? depth->NativeHandle() : 0,0);
    if (pass.colors.empty()) { glDrawBuffer(GL_NONE); glReadBuffer(GL_NONE); }
    else glDrawBuffers(static_cast<GLsizei>(pass.colors.size()),draw);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) { glDeleteFramebuffers(1,&name); ++releases_; return 0; }
    const auto watch = [this, weak=std::weak_ptr<FOpenGLFramebufferCache>(shared_from_this())](FRHITexture* tex) {
        if (tex && watchedTextures_.insert(tex->ResourceId()).second)
            tex->OnDestroy([weak](std::uint64_t id) { if (auto cache=weak.lock()) cache->Invalidate(id); });
    };
    for (const auto& attachment:pass.colors) watch(attachment.texture);
    watch(depth);
    entries_.emplace(std::move(key),name); return name;
}
FOpenGLPipeline::FOpenGLPipeline(std::shared_ptr<unsigned> p, std::uint64_t g, const FRHIGraphicsPipelineDesc& d)
    : owner(std::move(p)), program(*owner), generation(g), desc(d), vertex(d.vertexSource ? d.vertexSource : ""), geometry(d.geometrySource ? d.geometrySource : ""), fragment(d.fragmentSource ? d.fragmentSource : ""),
      tessControl(d.tessControlSource ? d.tessControlSource : ""), tessEvaluation(d.tessEvaluationSource ? d.tessEvaluationSource : "")
{
    desc.tessControlSource = d.tessControlSource ? tessControl.c_str() : nullptr;
    desc.tessEvaluationSource = d.tessEvaluationSource ? tessEvaluation.c_str() : nullptr;
    desc.vertexSource = vertex.c_str(); desc.geometrySource = d.geometrySource ? geometry.c_str() : nullptr; desc.fragmentSource = d.fragmentSource ? fragment.c_str() : nullptr; }
FOpenGLPipeline::~FOpenGLPipeline() {
    if (arrayBuffer && Current(generation)) glDeleteBuffers(1, &arrayBuffer);
}
int FOpenGLPipeline::UniformLocation(const char* name) const { return glGetUniformLocation(program, name); }
struct FOpenGLDevice::FPipelineEntry { std::unique_ptr<FOpenGLPipeline> pipeline; };
FOpenGLDevice::FOpenGLDevice(std::uint64_t generation) : framebufferCache_(std::make_shared<FOpenGLFramebufferCache>(generation)), generation_(generation) {}
FOpenGLDevice::~FOpenGLDevice() { assert(IsInRenderingThread());
    for(auto& callback:backbufferReadbacks_) { FRHIReadbackResult r; r.error="backbuffer was not presented"; readbacks_.emplace_back(std::move(callback),std::move(r)); }
    backbufferReadbacks_.clear(); PumpReadbacks(); }
glm::mat4 FOpenGLDevice::ClipSpaceCorrectionMatrix()
{
    glm::mat4 correction(1.0f);
    correction[0][0] = -1.0f; correction[1][1] = -1.0f; correction[3][3] = -1.0f;
    return correction;
}
glm::mat4 FOpenGLDevice::ClipSpaceCorrection() const { return ClipSpaceCorrectionMatrix(); }
bool FOpenGLDevice::IsContextActive() const { return Current(generation_); }
unsigned FOpenGLDevice::AcquireFramebuffer(const FRHIRenderPassDesc& pass) {
    assert(IsInRenderingThread());
    FOpenGLStateScope restore;
    return framebufferCache_->Acquire(pass);
}
std::unique_ptr<FRHICommandList> FOpenGLDevice::CreateCommandList() {
    assert(IsInRenderingThread());
    if (!Current(generation_)) return {};
    return std::make_unique<FOpenGLCommandList>(generation_, framebufferCache_);
}
static bool ReadOpenGLTexture(FRHITexture& texture, std::uint64_t generation, std::vector<std::uint8_t>& out, std::string& error) {
    assert(IsInRenderingThread());
    auto* t = dynamic_cast<FTexture*>(&texture);
    auto* external = dynamic_cast<FOpenGLExternalTexture*>(&texture);
    if ((!t && !external) || !Current(generation) || (t && t->generation != generation) || !texture.NativeHandle()) {
        out.clear(); error = "invalid GL texture or context"; return false;
    }
    if (!DrainGLErrors()) { out.clear(); error="could not drain GL errors"; return false; }
    const auto& desc = texture.Desc();
    if(desc.width<=0 || desc.height<=0) { out.clear(); error="invalid GL texture dimensions"; return false; }
    const auto fmt = Format(desc.format);
    GLenum type = fmt.type;
    std::size_t channels = 4, componentBytes = 1;
    switch (desc.format) {
    case ERHIPixelFormat::R8: channels=1; break;
    case ERHIPixelFormat::RGB8: channels=3; break;
    case ERHIPixelFormat::RGB16F: channels=3; componentBytes=2; type=GL_HALF_FLOAT; break;
    case ERHIPixelFormat::RGBA16F: componentBytes=2; type=GL_HALF_FLOAT; break;
    case ERHIPixelFormat::RGBA32F: componentBytes=4; break;
    case ERHIPixelFormat::RG32UI: channels=2; componentBytes=4; break;
    case ERHIPixelFormat::Depth24: channels=1; componentBytes=4; type=GL_FLOAT; break;
    default: break;
    }
    const std::size_t stride=static_cast<std::size_t>(desc.width)*channels*componentBytes;
    const unsigned layers=desc.cube ? 6u : 1u;
    out.resize(stride*static_cast<std::size_t>(desc.height)*layers);
    GLint prior=0, pixelBuffer=0;
    const GLenum names[]={GL_PACK_ALIGNMENT,GL_PACK_ROW_LENGTH,GL_PACK_IMAGE_HEIGHT,GL_PACK_SKIP_PIXELS,GL_PACK_SKIP_ROWS,GL_PACK_SKIP_IMAGES,GL_PACK_SWAP_BYTES,GL_PACK_LSB_FIRST};
    GLint values[8]{};
    const GLenum target=desc.cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
    glGetIntegerv(desc.cube ? GL_TEXTURE_BINDING_CUBE_MAP : GL_TEXTURE_BINDING_2D,&prior); glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&pixelBuffer);
    for (unsigned i=0;i<8;++i) glGetIntegerv(names[i],&values[i]);
    glBindBuffer(GL_PIXEL_PACK_BUFFER,0); glPixelStorei(GL_PACK_ALIGNMENT,1);
    for (unsigned i=1;i<8;++i) glPixelStorei(names[i],0);
    glBindTexture(target,texture.NativeHandle());
    for (unsigned layer=0;layer<layers;++layer)
        glGetTexImage(desc.cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X+layer : target,0,fmt.external,type,out.data()+stride*desc.height*layer);
    const GLenum glError=glGetError();
    glBindTexture(target,prior);
    for (unsigned i=0;i<8;++i) glPixelStorei(names[i],values[i]);
    glBindBuffer(GL_PIXEL_PACK_BUFFER,pixelBuffer);
    if (glError!=GL_NO_ERROR) { DrainGLErrors(); out.clear(); error="glGetTexImage failed"; return false; }
    for (unsigned layer=0;layer<layers;++layer) for (int y=0;y<desc.height/2;++y) for (std::size_t x=0;x<stride;++x)
        std::swap(out[(static_cast<std::size_t>(layer)*desc.height+y)*stride+x],out[(static_cast<std::size_t>(layer)*desc.height+desc.height-1-y)*stride+x]);
    error.clear(); return true;
}
bool FOpenGLDevice::ReadbackTexture(FRHITexture& texture, FRHIReadbackCallback callback) {
    assert(IsInRenderingThread()); ++readbackStats_.requests; ++readbackStats_.fullTextureRequests;
    FRHIReadbackResult result; const auto& d=texture.Desc();
    result.width=d.width; result.height=d.height; result.layers=d.cube ? 6u : 1u; result.format=d.format;
    result.ok=ReadOpenGLTexture(texture,generation_,result.bytes,result.error);
    if (result.ok) ++readbackStats_.copies;
    readbacks_.emplace_back(std::move(callback),std::move(result)); readbackStats_.pending=readbacks_.size()+backbufferReadbacks_.size();
    return readbacks_.back().second.ok;
}
bool FOpenGLDevice::ReadbackTextureRegion(FRHITexture& texture, int x, int y, int width, int height, FRHIReadbackCallback callback) {
    assert(IsInRenderingThread()); ++readbackStats_.requests; ++readbackStats_.regionRequests;
    FRHIReadbackResult result; const auto& d=texture.Desc();
    result.width=width > 0 ? width : 0; result.height=height > 0 ? height : 0; result.format=d.format;
    auto* t=dynamic_cast<FTexture*>(&texture);
    auto* external=dynamic_cast<FOpenGLExternalTexture*>(&texture);
    if ((!t && !external) || !Current(generation_) || (t && t->generation != generation_) || !texture.NativeHandle() ||
        d.cube || d.arrayLayers || x<0 || y<0 || width<=0 || height<=0 || x>d.width-width || y>d.height-height) {
        result.error="invalid GL texture or readback region";
    } else {
        const auto fmt=Format(d.format); GLenum type=fmt.type;
        size_t channels=4, component=1;
        switch(d.format) {
        case ERHIPixelFormat::R8: channels=1; break;
        case ERHIPixelFormat::RGB8: channels=3; break;
        case ERHIPixelFormat::RGB16F: channels=3; component=2; type=GL_HALF_FLOAT; break;
        case ERHIPixelFormat::RGBA16F: component=2; type=GL_HALF_FLOAT; break;
        case ERHIPixelFormat::RGBA32F: component=4; break;
        case ERHIPixelFormat::RG32UI: channels=2; component=4; break;
        case ERHIPixelFormat::Depth24: channels=1; component=4; type=GL_FLOAT; break;
        default: break;
        }
        const size_t stride=static_cast<size_t>(width)*channels*component;
        GLint framebuffer=0, pixelBuffer=0; GLuint temporary=0;
        const GLenum names[]={GL_PACK_ALIGNMENT,GL_PACK_ROW_LENGTH,GL_PACK_IMAGE_HEIGHT,GL_PACK_SKIP_PIXELS,GL_PACK_SKIP_ROWS,GL_PACK_SKIP_IMAGES,GL_PACK_SWAP_BYTES,GL_PACK_LSB_FIRST};
        GLint values[8]{};
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&framebuffer); glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&pixelBuffer);
        for(unsigned i=0;i<8;++i) glGetIntegerv(names[i],&values[i]);
        DrainGLErrors(); glGenFramebuffers(1,&temporary); glBindFramebuffer(GL_READ_FRAMEBUFFER,temporary);
        const bool depth=d.format==ERHIPixelFormat::Depth24;
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER,depth ? GL_DEPTH_ATTACHMENT : GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture.NativeHandle(),0);
        glReadBuffer(depth ? GL_NONE : GL_COLOR_ATTACHMENT0);
        glBindBuffer(GL_PIXEL_PACK_BUFFER,0); glPixelStorei(GL_PACK_ALIGNMENT,1); for(unsigned i=1;i<8;++i) glPixelStorei(names[i],0);
        if(glCheckFramebufferStatus(GL_READ_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE) {
            result.bytes.resize(stride*height);
            glReadPixels(x,d.height-y-height,width,height,fmt.external,type,result.bytes.data());
            if(glGetError()==GL_NO_ERROR) {
                for(int row=0;row<height/2;++row) for(size_t col=0;col<stride;++col)
                    std::swap(result.bytes[static_cast<size_t>(row)*stride+col],result.bytes[static_cast<size_t>(height-1-row)*stride+col]);
                result.ok=true; ++readbackStats_.copies;
            }
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER,framebuffer); glDeleteFramebuffers(1,&temporary);
        glBindBuffer(GL_PIXEL_PACK_BUFFER,pixelBuffer); for(unsigned i=0;i<8;++i) glPixelStorei(names[i],values[i]);
        if(!result.ok) { DrainGLErrors(); result.bytes.clear(); result.error="GL region readback failed"; }
    }
    const bool ok=result.ok; readbacks_.emplace_back(std::move(callback),std::move(result));
    readbackStats_.pending=readbacks_.size()+backbufferReadbacks_.size(); return ok;
}
bool FOpenGLDevice::RequestBackbufferReadback(FRHIReadbackCallback callback) {
    assert(IsInRenderingThread());
    ++readbackStats_.requests; backbufferReadbacks_.push_back(std::move(callback));
    readbackStats_.pending=readbacks_.size()+backbufferReadbacks_.size(); return true;
}
void FOpenGLDevice::CapturePendingBackbuffer(int width,int height) {
    assert(IsInRenderingThread()); if(backbufferReadbacks_.empty()) return;
    auto pending=std::move(backbufferReadbacks_); backbufferReadbacks_.clear();
    for(auto& callback:pending) {
        FRHIReadbackResult result; result.width=width; result.height=height; result.format=ERHIPixelFormat::RGBA8;
        if(width<=0 || height<=0 || !Current(generation_)) result.error="GL backbuffer unavailable";
        else {
            GLint framebuffer=0,readBuffer=0,buffer=0; const GLenum names[]={GL_PACK_ALIGNMENT,GL_PACK_ROW_LENGTH,GL_PACK_IMAGE_HEIGHT,GL_PACK_SKIP_PIXELS,GL_PACK_SKIP_ROWS,GL_PACK_SKIP_IMAGES,GL_PACK_SWAP_BYTES,GL_PACK_LSB_FIRST}; GLint values[8]{};
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&framebuffer); glBindFramebuffer(GL_READ_FRAMEBUFFER,0); glGetIntegerv(GL_READ_BUFFER,&readBuffer);
            glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&buffer); for(unsigned i=0;i<8;++i) glGetIntegerv(names[i],&values[i]);
            glBindBuffer(GL_PIXEL_PACK_BUFFER,0); glPixelStorei(GL_PACK_ALIGNMENT,1); for(unsigned i=1;i<8;++i) glPixelStorei(names[i],0);
            glReadBuffer(GL_BACK); const size_t stride=static_cast<size_t>(width)*4; result.bytes.resize(stride*height);
            DrainGLErrors();
            glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,result.bytes.data()); const GLenum error=glGetError();
            glReadBuffer(readBuffer); glBindFramebuffer(GL_READ_FRAMEBUFFER,framebuffer); glBindBuffer(GL_PIXEL_PACK_BUFFER,buffer);
            for(unsigned i=0;i<8;++i) glPixelStorei(names[i],values[i]);
            if(error!=GL_NO_ERROR) { DrainGLErrors(); result.bytes.clear(); result.error="GL backbuffer readback failed"; }
            else { for(int y=0;y<height/2;++y) for(size_t x=0;x<stride;++x) std::swap(result.bytes[static_cast<size_t>(y)*stride+x],result.bytes[static_cast<size_t>(height-1-y)*stride+x]); result.ok=true; ++readbackStats_.copies; }
        }
        readbacks_.emplace_back(std::move(callback),std::move(result));
    }
    readbackStats_.pending=readbacks_.size();
}
void FOpenGLDevice::PumpReadbacks() {
    assert(IsInRenderingThread()); auto ready=std::move(readbacks_); readbacks_.clear(); readbackStats_.pending=backbufferReadbacks_.size();
    for (auto& item:ready) { if(item.second.ok) ++readbackStats_.completed; else ++readbackStats_.failed; if(item.first) item.first(std::move(item.second)); }
}
void FOpenGLDevice::FlushReadbacks() { PumpReadbacks(); }
FGlobalShaderMap* FOpenGLDevice::GlobalShaderMap() { assert(IsInRenderingThread());
    if (!shaderMap_) shaderMap_=std::make_unique<FGlobalShaderMap>();
    return shaderMap_.get();
}
bool FOpenGLDevice::BuildShaderParameterLayout(FRHIGraphicsPipeline& generic, const std::vector<FShaderParameterField>& fields, FShaderParameterLayout& layout, std::string& diagnostic)
{ assert(IsInRenderingThread());
    auto* pipeline=dynamic_cast<FOpenGLPipeline*>(&generic);
    if (!pipeline || !Current(generation_) || pipeline->generation!=generation_) { diagnostic="invalid shader pipeline or context"; return false; }
    struct Active { std::string name; GLenum type; GLint count; GLint location; unsigned unit; };
    std::vector<Active> active; GLint count=0,maxLength=0;
    glGetProgramiv(pipeline->program,GL_ACTIVE_UNIFORMS,&count);
    glGetProgramiv(pipeline->program,GL_ACTIVE_UNIFORM_MAX_LENGTH,&maxLength);
    std::vector<char> name(static_cast<std::size_t>(std::max(maxLength,1)));
    unsigned nextUnit=0;
    GLint arrayBlock = -1, arrayBytes = 0;
    for (GLint i=0;i<count;++i) {
        GLsizei length=0; GLint size=0; GLenum type=0;
        glGetActiveUniform(pipeline->program,static_cast<GLuint>(i),maxLength,&length,&size,&type,name.data());
        std::string uniform(name.data(),static_cast<std::size_t>(length));
        GLint location=glGetUniformLocation(pipeline->program,uniform.c_str());
        if (location < 0) {
            const GLuint index = static_cast<GLuint>(i);
            GLint block = -1, offset = 0, stride = 0;
            glGetActiveUniformsiv(pipeline->program,1,&index,GL_UNIFORM_BLOCK_INDEX,&block);
            if (block >= 0) {
                glGetActiveUniformsiv(pipeline->program,1,&index,GL_UNIFORM_OFFSET,&offset);
                glGetActiveUniformsiv(pipeline->program,1,&index,GL_UNIFORM_ARRAY_STRIDE,&stride);
                glGetActiveUniformBlockiv(pipeline->program,block,GL_UNIFORM_BLOCK_DATA_SIZE,&arrayBytes);
                if (arrayBlock >= 0 || type != GL_FLOAT_VEC3 || offset || stride != 16 || arrayBytes != size*16) {
                    diagnostic = "unsupported GL uniform block layout: " + uniform;
                    return false;
                }
                arrayBlock = block;
                location = FOpenGLPipeline::BlockArrayLocation;
            }
        }
        if (uniform.size()>=3 && uniform.compare(uniform.size()-3,3,"[0]")==0) uniform.resize(uniform.size()-3);
        bool sampler=type==GL_SAMPLER_2D || type==GL_UNSIGNED_INT_SAMPLER_2D || type==GL_INT_SAMPLER_2D || type==GL_SAMPLER_CUBE;
        active.push_back({uniform,type,size,location,sampler ? nextUnit++ : 0});
    }
    auto compatible=[](EShaderParameterType expected, GLenum actual, GLint size) {
        switch(expected) {
        case EShaderParameterType::Texture:return actual==GL_SAMPLER_2D || actual==GL_UNSIGNED_INT_SAMPLER_2D || actual==GL_INT_SAMPLER_2D || actual==GL_SAMPLER_CUBE;
        case EShaderParameterType::Int:return actual==GL_INT || actual==GL_BOOL;
        case EShaderParameterType::UInt:return actual==GL_UNSIGNED_INT;
        case EShaderParameterType::Float:return actual==GL_FLOAT;
        case EShaderParameterType::Vec2:return actual==GL_FLOAT_VEC2;
        case EShaderParameterType::IVec2:return actual==GL_INT_VEC2;
        case EShaderParameterType::Vec3:return actual==GL_FLOAT_VEC3 && size==1;
        case EShaderParameterType::Vec4:return actual==GL_FLOAT_VEC4;
        case EShaderParameterType::Mat3:return actual==GL_FLOAT_MAT3;
        case EShaderParameterType::Mat4:return actual==GL_FLOAT_MAT4;
        case EShaderParameterType::Vec3Array:return actual==GL_FLOAT_VEC3;
        } return false;
    };
    layout.bindings.clear(); std::string errors, warnings;
    for (const auto& field:fields) {
        if (field.vulkanOnly) continue;
        const auto it=std::find_if(active.begin(),active.end(),[&](const Active& a){return a.name==field.name;});
        if (it==active.end()) {
            warnings+=std::string("inactive uniform: ")+field.name+"; ";
            if (pipeline->warnedInactiveUniforms.insert(field.name).second)
                std::cerr << "[Shader] warning: inactive uniform: " << field.name << '\n';
            continue;
        }
        if (!compatible(field.type,it->type,it->count) || static_cast<std::uint32_t>(it->count)>field.count) { errors+=std::string("type mismatch: ")+field.name+"; "; continue; }
        layout.bindings.push_back({field.offset,field.type,it->location,it->unit,static_cast<std::uint32_t>(it->count)});
    }
    for (const auto& a:active) if (std::none_of(fields.begin(),fields.end(),[&](const FShaderParameterField& f){return a.name==f.name;})) errors+="missing in parameter struct: "+a.name+"; ";
    if (!errors.empty()) { layout.bindings.clear(); diagnostic=errors+warnings; return false; }
    if (arrayBlock >= 0) {
        glUniformBlockBinding(pipeline->program,arrayBlock,0);
        if (!pipeline->arrayBuffer) {
            GLint previous = 0;
            glGetIntegerv(GL_UNIFORM_BUFFER_BINDING,&previous);
            glGenBuffers(1,&pipeline->arrayBuffer);
            glBindBuffer(GL_UNIFORM_BUFFER,pipeline->arrayBuffer);
            glBufferData(GL_UNIFORM_BUFFER,arrayBytes,nullptr,GL_STREAM_DRAW);
            glBindBuffer(GL_UNIFORM_BUFFER,previous);
            if (!pipeline->arrayBuffer || !DrainGLErrors()) {
                diagnostic = "GL uniform block allocation failed";
                return false;
            }
        }
    }
    GLint prior=0; glGetIntegerv(GL_CURRENT_PROGRAM,&prior); glUseProgram(pipeline->program);
    for(const auto& a:active) if(a.type==GL_SAMPLER_2D || a.type==GL_UNSIGNED_INT_SAMPLER_2D || a.type==GL_INT_SAMPLER_2D || a.type==GL_SAMPLER_CUBE) glUniform1i(a.location,static_cast<GLint>(a.unit));
    glUseProgram(static_cast<GLuint>(prior)); diagnostic=warnings; return true;
}
std::unique_ptr<FRHITexture> FOpenGLDevice::CreateTexture(const FRHITextureDesc& d)
{ assert(IsInRenderingThread());
    if (d.storage) { std::cerr << "[RHI] OpenGL storage textures are unsupported by this RHI\n"; return {}; }
    if (d.arrayLayers > 1) { std::cerr << "[RHI] OpenGL texture arrays are unsupported by this RHI\n"; return {}; }
    if (!Current(generation_) || d.width <= 0 || d.height <= 0 || !DrainGLErrors()) return {};
    FPixelUnpackGuard unpack;
    const GLenum target=d.cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
    GLint prior=0; glGetIntegerv(d.cube ? GL_TEXTURE_BINDING_CUBE_MAP : GL_TEXTURE_BINDING_2D, &prior);
    GLuint n=0; glGenTextures(1, &n);
    if (!n) return {};
    glBindTexture(target, n); const auto f=Format(d.format);
    for (int face=0;face<(d.cube ? 6 : 1);++face)
        glTexImage2D(d.cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X+face : target, 0, f.internal, d.width, d.height, 0, f.external, f.type, d.initialData);
    const GLenum error=glGetError();
    if (error != GL_NO_ERROR) {
        glBindTexture(target, static_cast<GLuint>(prior));
        glDeleteTextures(1, &n);
        DrainGLErrors();
        std::cerr << "[OpenGL] texture allocation failed " << d.width << 'x' << d.height
                  << " (GL error " << error << ")\n";
        return {};
    }
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, Filter(d.minFilter));
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, Filter(d.magFilter));
    glTexParameteri(target, GL_TEXTURE_WRAP_S, Address(d.addressU));
    glTexParameteri(target, GL_TEXTURE_WRAP_T, Address(d.addressV));
    if (d.cube) glTexParameteri(target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    if (d.format == ERHIPixelFormat::Depth24) glTexParameteri(target, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    if (d.anisotropy > 1.0f && GLEW_EXT_texture_filter_anisotropic) glTexParameterf(target, GL_TEXTURE_MAX_ANISOTROPY_EXT, d.anisotropy);
    if (d.generateMipmaps) glGenerateMipmap(target);
    glBindTexture(target, static_cast<GLuint>(prior));
    return std::unique_ptr<FRHITexture>(new FTexture(d,n,generation_));
}
std::unique_ptr<FRHIBuffer> FOpenGLDevice::CreateBuffer(ERHIBufferUsage usage, const void* data, std::size_t bytes)
{ assert(IsInRenderingThread());
    if (usage == ERHIBufferUsage::Storage) { std::cerr << "[RHI] OpenGL storage buffers are unsupported by this RHI\n"; return {}; }
    if (!Current(generation_) || !bytes || (!data && usage!=ERHIBufferUsage::Instance) || !DrainGLErrors()) return {};
    GLint prior=0; glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prior); GLuint n=0; glGenBuffers(1,&n);
    if (!n) return {};
    glBindBuffer(GL_ARRAY_BUFFER,n); glBufferData(GL_ARRAY_BUFFER,bytes,data,usage==ERHIBufferUsage::Instance ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW); glBindBuffer(GL_ARRAY_BUFFER,prior);
    if (glGetError() != GL_NO_ERROR) { DrainGLErrors(); glDeleteBuffers(1, &n); return {}; }
    return std::unique_ptr<FRHIBuffer>(new FBuffer(n,bytes,generation_,usage));
}
bool FOpenGLDevice::UpdateBuffer(FRHIBuffer& b, const void* data, std::size_t bytes)
{ assert(IsInRenderingThread());
    auto* buffer=dynamic_cast<FBuffer*>(&b); if (!buffer || !Current(generation_) || buffer->generation != generation_ || !bytes || !data || !DrainGLErrors()) return false;
    GLint prior=0; glGetIntegerv(GL_ARRAY_BUFFER_BINDING,&prior); glBindBuffer(GL_ARRAY_BUFFER,buffer->name);
    const bool reuse=buffer->usage==ERHIBufferUsage::Instance && bytes<=buffer->capacity;
    if (reuse) glBufferSubData(GL_ARRAY_BUFFER,0,bytes,data);
    else glBufferData(GL_ARRAY_BUFFER,bytes,data,buffer->usage==ERHIBufferUsage::Instance ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER,prior);
    if (glGetError() != GL_NO_ERROR) { DrainGLErrors(); return false; }
    if (!reuse) buffer->capacity=bytes;
    buffer->SetSize(bytes); return true;
}
bool FOpenGLDevice::UpdateBufferRange(FRHIBuffer& b, std::size_t offset, const void* data, std::size_t bytes)
{ assert(IsInRenderingThread());
    auto* buffer=dynamic_cast<FBuffer*>(&b);
    if (!buffer || !Current(generation_) || buffer->generation!=generation_ || !data || !bytes ||
        offset>buffer->Size() || bytes>buffer->Size()-offset || !DrainGLErrors()) return false;
    GLint prior=0; glGetIntegerv(GL_ARRAY_BUFFER_BINDING,&prior); glBindBuffer(GL_ARRAY_BUFFER,buffer->name);
    glBufferSubData(GL_ARRAY_BUFFER,offset,bytes,data); glBindBuffer(GL_ARRAY_BUFFER,prior);
    if(glGetError()!=GL_NO_ERROR) { DrainGLErrors(); return false; }
    return true;
}
bool FOpenGLDevice::SupportsTessellation() const { return GLEW_VERSION_4_0 && glPatchParameteri; }

FRHIGraphicsPipeline* FOpenGLDevice::GetOrCreatePipeline(const FRHIGraphicsPipelineDesc& d, std::string& diagnostic)
{ assert(IsInRenderingThread());
    if (!Current(generation_) || !d.vertexSource) { diagnostic="invalid context or vertex source"; return nullptr; }
    if (bool(d.patchControlPoints) != bool(d.tessControlSource) || bool(d.patchControlPoints) != bool(d.tessEvaluationSource) ||
        (d.patchControlPoints && !SupportsTessellation())) {
        diagnostic="invalid OpenGL patch pipeline"; return nullptr;
    }
    for (auto& e : pipelines_) {
        auto& p=*e->pipeline; auto& q=p.desc;
        if (q.patchControlPoints == d.patchControlPoints &&
            (!d.patchControlPoints || (p.tessControl == d.tessControlSource && p.tessEvaluation == d.tessEvaluationSource)) &&
            p.vertex == d.vertexSource && bool(q.geometrySource)==bool(d.geometrySource) && (!d.geometrySource || p.geometry == d.geometrySource) && bool(q.fragmentSource)==bool(d.fragmentSource) && (!d.fragmentSource || p.fragment == d.fragmentSource)
            && q.depthTest==d.depthTest && q.depthWrite==d.depthWrite && q.blendMode==d.blendMode && q.depthCompare==d.depthCompare
            && q.colorWriteMask==d.colorWriteMask && q.polygonMode==d.polygonMode && q.cullMode==d.cullMode && q.frontFace==d.frontFace
            && q.permutationId==d.permutationId && EqualLayout(q.vertexLayout,d.vertexLayout) && EqualLayout(q.instanceLayout,d.instanceLayout) && q.colorFormats==d.colorFormats && q.depthFormat==d.depthFormat) return &p;
    }
    for (auto& e : pipelines_) {
        auto& p=*e->pipeline; auto& q=p.desc;
        if (q.patchControlPoints == d.patchControlPoints &&
            (!d.patchControlPoints || (p.tessControl == d.tessControlSource && p.tessEvaluation == d.tessEvaluationSource)) &&
            p.vertex == d.vertexSource && bool(q.geometrySource)==bool(d.geometrySource) && (!d.geometrySource || p.geometry==d.geometrySource)
            && bool(q.fragmentSource)==bool(d.fragmentSource) && (!d.fragmentSource || p.fragment==d.fragmentSource)) {
            auto entry=std::unique_ptr<FPipelineEntry>(new FPipelineEntry);
            entry->pipeline.reset(new FOpenGLPipeline(p.owner,generation_,d));
            auto* result=entry->pipeline.get(); pipelines_.push_back(std::move(entry)); diagnostic.clear(); return result;
        }
    }
    const GLuint program = glCreateProgram();
    auto attach = [&](GLenum stage, const char* source) {
        if (!source) return true;
        const GLuint shader = Compile(stage, source, diagnostic);
        if (!shader) return false;
        glAttachShader(program, shader);
        glDeleteShader(shader);
        return true;
    };
    if (!attach(GL_VERTEX_SHADER, d.vertexSource) ||
        !attach(GL_TESS_CONTROL_SHADER, d.tessControlSource) ||
        !attach(GL_TESS_EVALUATION_SHADER, d.tessEvaluationSource) ||
        !attach(GL_GEOMETRY_SHADER, d.geometrySource) ||
        !attach(GL_FRAGMENT_SHADER, d.fragmentSource)) {
        glDeleteProgram(program); return nullptr;
    }
    glLinkProgram(program);
    GLint linked=0; glGetProgramiv(program,GL_LINK_STATUS,&linked);
    if (!linked) { GLint len=0; glGetProgramiv(program,GL_INFO_LOG_LENGTH,&len); std::string log(static_cast<std::size_t>(std::max(len,1)),'\0'); GLsizei written=0; glGetProgramInfoLog(program,len,&written,&log[0]); log.resize(written); diagnostic="program link failed: "+log; glDeleteProgram(program); return nullptr; }
    auto owner=std::shared_ptr<unsigned>(new unsigned(program), [generation=generation_](unsigned* p) { if (*p && Current(generation)) glDeleteProgram(*p); delete p; });
    auto e=std::unique_ptr<FPipelineEntry>(new FPipelineEntry); e->pipeline.reset(new FOpenGLPipeline(std::move(owner),generation_,d)); auto* result=e->pipeline.get(); pipelines_.push_back(std::move(e)); diagnostic.clear(); return result;
}

bool FOpenGLDevice::UpdateR8Region(FRHITexture& texture, int x, int y, int w, int h, const uint8_t* data)
{
    assert(IsInRenderingThread());
    auto* t = dynamic_cast<FTexture*>(&texture);
    const auto& d = texture.Desc();
    if (!t || t->generation != generation_ || !Current(generation_) || !data ||
        d.format != ERHIPixelFormat::R8 || d.cube || d.arrayLayers || d.generateMipmaps ||
        x < 0 || y < 0 || w <= 0 || h <= 0 || x > d.width - w || y > d.height - h) return false;
    DrainGLErrors();
    FPixelUnpackGuard unpack;
    GLint prior = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prior);
    glBindTexture(GL_TEXTURE_2D, t->name);
    glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RED, GL_UNSIGNED_BYTE, data);
    const bool uploaded = glGetError() == GL_NO_ERROR;
    glBindTexture(GL_TEXTURE_2D, prior);
    return DrainGLErrors() && uploaded;
}

bool FOpenGLDevice::UpdateTextureAnisotropy(FRHITexture& texture, float value)
{ assert(IsInRenderingThread());
    auto* t=dynamic_cast<FTexture*>(&texture);
    if (!t || t->generation != generation_ || !Current(generation_) ||
        !GLEW_EXT_texture_filter_anisotropic) return false;
    GLint previous=0; glGetIntegerv(GL_TEXTURE_BINDING_2D,&previous);
    glBindTexture(GL_TEXTURE_2D,t->name);
    glTexParameterf(GL_TEXTURE_2D,GL_TEXTURE_MAX_ANISOTROPY_EXT,value);
    glBindTexture(GL_TEXTURE_2D,previous);
    return true;
}
bool FOpenGLDevice::DrainErrors() { assert(IsInRenderingThread()); return DrainGLErrors(); }
void FOpenGLDevice::GeometryLimits(int& uniforms, int& textures) const
{ assert(IsInRenderingThread());
    glGetIntegerv(GL_MAX_GEOMETRY_UNIFORM_COMPONENTS,&uniforms);
    glGetIntegerv(GL_MAX_GEOMETRY_TEXTURE_IMAGE_UNITS,&textures);
}

void FOpenGLDevice::RasterLightingLimits(int& uniforms, int& textures) const {
    assert(IsInRenderingThread());
    GLint fragment=0, geometry=0;
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_COMPONENTS, &fragment);
    glGetIntegerv(GL_MAX_GEOMETRY_UNIFORM_COMPONENTS, &geometry);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &textures);
    uniforms=std::min(fragment, geometry);
}

void FOpenGLDevice::RenderTargetLimits(int& attachments, int& drawBuffers, int& size) const {
    assert(IsInRenderingThread());
    glGetIntegerv(GL_MAX_COLOR_ATTACHMENTS,&attachments);
    glGetIntegerv(GL_MAX_DRAW_BUFFERS,&drawBuffers);
    glGetIntegerv(GL_MAX_TEXTURE_SIZE,&size);
}

void FOpenGLDevice::TextureAnisotropyLimit(bool& supported, float& maximum) const {
    assert(IsInRenderingThread());
    const auto policy=TextureSamplingPolicyForContext(generation_,1.0f);
    supported=policy.anisotropySupported; maximum=policy.maximumAnisotropy;
}

#endif // ENGINE_WITH_GL
