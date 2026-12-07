#include "FOpenGLDevice.h"
#include "FOpenGLPipeline.h"
#include "FRenderTarget.h"
#include "FPixelUnpackGuard.h"
#include <GL/glew.h>
#include <algorithm>
#include <cstring>
#include <sstream>
#include <utility>

namespace
{
bool EqualLayout(const FRHIVertexLayout& a, const FRHIVertexLayout& b)
{
    if (a.stride != b.stride || a.attributes.size() != b.attributes.size()) return false;
    for (std::size_t i = 0; i < a.attributes.size(); ++i) {
        const auto& x=a.attributes[i]; const auto& y=b.attributes[i];
        if (x.location!=y.location || x.components!=y.components || x.type!=y.type || x.normalized!=y.normalized || x.offset!=y.offset) return false;
    }
    return true;
}
bool Current(std::uint64_t generation) { return generation != 0 && ActiveRenderTargetContextGeneration() == generation; }
struct FFormat { GLint internal; GLenum external, type; };
FFormat Format(ERHIPixelFormat f)
{
    switch (f) {
    case ERHIPixelFormat::RGB8: return {GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE};
    case ERHIPixelFormat::RGBA8: return {GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE};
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
    FBuffer(GLuint n, std::size_t s, std::uint64_t g) : FRHIBuffer(s), name(n), generation(g) {}
    ~FBuffer() override { if (name && Current(generation)) glDeleteBuffers(1, &name); }
    unsigned NativeHandle() const override { return name; }
    void SetSize(std::size_t s) { size_ = s; }
    GLuint name; std::uint64_t generation;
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
FOpenGLPipeline::FOpenGLPipeline(std::shared_ptr<unsigned> p, std::uint64_t g, const FRHIGraphicsPipelineDesc& d)
    : owner(std::move(p)), program(*owner), generation(g), desc(d), vertex(d.vertexSource ? d.vertexSource : ""), geometry(d.geometrySource ? d.geometrySource : ""), fragment(d.fragmentSource ? d.fragmentSource : "")
{ desc.vertexSource = vertex.c_str(); desc.geometrySource = d.geometrySource ? geometry.c_str() : nullptr; desc.fragmentSource = d.fragmentSource ? fragment.c_str() : nullptr; }
FOpenGLPipeline::~FOpenGLPipeline() = default;
int FOpenGLPipeline::UniformLocation(const char* name) const { return glGetUniformLocation(program, name); }
struct FOpenGLDevice::FPipelineEntry { std::unique_ptr<FOpenGLPipeline> pipeline; };
FOpenGLDevice::FOpenGLDevice(std::uint64_t generation) : generation_(generation) {}
FOpenGLDevice::~FOpenGLDevice() = default;
std::unique_ptr<FRHITexture> FOpenGLDevice::CreateTexture(const FRHITextureDesc& d)
{
    if (!Current(generation_) || d.width <= 0 || d.height <= 0) return {};
    FPixelUnpackGuard unpack;
    GLint prior=0; glGetIntegerv(GL_TEXTURE_BINDING_2D, &prior);
    GLuint n=0; glGenTextures(1, &n);
    if (!n) return {};
    glBindTexture(GL_TEXTURE_2D, n); const auto f=Format(d.format);
    glTexImage2D(GL_TEXTURE_2D, 0, f.internal, d.width, d.height, 0, f.external, f.type, d.initialData);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, Filter(d.minFilter));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, Filter(d.magFilter));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, Address(d.addressU));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, Address(d.addressV));
    if (d.format == ERHIPixelFormat::Depth24) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    if (d.anisotropy > 1.0f && GLEW_EXT_texture_filter_anisotropic) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, d.anisotropy);
    if (d.generateMipmaps) glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prior));
    return std::unique_ptr<FRHITexture>(new FTexture(d,n,generation_));
}
std::unique_ptr<FRHIBuffer> FOpenGLDevice::CreateBuffer(ERHIBufferUsage, const void* data, std::size_t bytes)
{
    if (!Current(generation_) || !bytes || !data || !DrainGLErrors()) return {};
    GLint prior=0; glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prior); GLuint n=0; glGenBuffers(1,&n);
    if (!n) return {};
    glBindBuffer(GL_ARRAY_BUFFER,n); glBufferData(GL_ARRAY_BUFFER,bytes,data,GL_STATIC_DRAW); glBindBuffer(GL_ARRAY_BUFFER,prior);
    if (glGetError() != GL_NO_ERROR) { DrainGLErrors(); glDeleteBuffers(1, &n); return {}; }
    return std::unique_ptr<FRHIBuffer>(new FBuffer(n,bytes,generation_));
}
bool FOpenGLDevice::UpdateBuffer(FRHIBuffer& b, const void* data, std::size_t bytes)
{
    auto* buffer=dynamic_cast<FBuffer*>(&b); if (!buffer || !Current(generation_) || buffer->generation != generation_ || !bytes || !data || !DrainGLErrors()) return false;
    GLint prior=0; glGetIntegerv(GL_ARRAY_BUFFER_BINDING,&prior); glBindBuffer(GL_ARRAY_BUFFER,buffer->name);
    glBufferData(GL_ARRAY_BUFFER,bytes,data,GL_STATIC_DRAW); glBindBuffer(GL_ARRAY_BUFFER,prior);
    if (glGetError() != GL_NO_ERROR) { DrainGLErrors(); return false; }
    buffer->SetSize(bytes); return true;
}
FRHIGraphicsPipeline* FOpenGLDevice::GetOrCreatePipeline(const FRHIGraphicsPipelineDesc& d, std::string& diagnostic)
{
    if (!Current(generation_) || !d.vertexSource) { diagnostic="invalid context or vertex source"; return nullptr; }
    for (auto& e : pipelines_) {
        auto& p=*e->pipeline; auto& q=p.desc;
        if (p.vertex == d.vertexSource && bool(q.geometrySource)==bool(d.geometrySource) && (!d.geometrySource || p.geometry == d.geometrySource) && bool(q.fragmentSource)==bool(d.fragmentSource) && (!d.fragmentSource || p.fragment == d.fragmentSource)
            && q.depthTest==d.depthTest && q.depthWrite==d.depthWrite && q.blend==d.blend && q.depthCompare==d.depthCompare
            && q.colorWriteMask==d.colorWriteMask && q.polygonMode==d.polygonMode
            && EqualLayout(q.vertexLayout,d.vertexLayout) && q.colorFormats==d.colorFormats && q.depthFormat==d.depthFormat) return &p;
    }
    for (auto& e : pipelines_) {
        auto& p=*e->pipeline; auto& q=p.desc;
        if (p.vertex == d.vertexSource && bool(q.geometrySource)==bool(d.geometrySource) && (!d.geometrySource || p.geometry==d.geometrySource)
            && bool(q.fragmentSource)==bool(d.fragmentSource) && (!d.fragmentSource || p.fragment==d.fragmentSource)) {
            auto entry=std::unique_ptr<FPipelineEntry>(new FPipelineEntry);
            entry->pipeline.reset(new FOpenGLPipeline(p.owner,generation_,d));
            auto* result=entry->pipeline.get(); pipelines_.push_back(std::move(entry)); diagnostic.clear(); return result;
        }
    }
    GLuint vs=Compile(GL_VERTEX_SHADER,d.vertexSource,diagnostic); if (!vs) return nullptr;
    GLuint gs=0; if (d.geometrySource) { gs=Compile(GL_GEOMETRY_SHADER,d.geometrySource,diagnostic); if (!gs) { glDeleteShader(vs); return nullptr; } }
    GLuint fs=0; if (d.fragmentSource) { fs=Compile(GL_FRAGMENT_SHADER,d.fragmentSource,diagnostic); if (!fs) { glDeleteShader(vs); if(gs) glDeleteShader(gs); return nullptr; } }
    GLuint program=glCreateProgram(); glAttachShader(program,vs); if(gs) glAttachShader(program,gs); if(fs) glAttachShader(program,fs); glLinkProgram(program);
    glDeleteShader(vs); if(gs) glDeleteShader(gs); if(fs) glDeleteShader(fs);
    GLint linked=0; glGetProgramiv(program,GL_LINK_STATUS,&linked);
    if (!linked) { GLint len=0; glGetProgramiv(program,GL_INFO_LOG_LENGTH,&len); std::string log(static_cast<std::size_t>(std::max(len,1)),'\0'); GLsizei written=0; glGetProgramInfoLog(program,len,&written,&log[0]); log.resize(written); diagnostic="program link failed: "+log; glDeleteProgram(program); return nullptr; }
    auto owner=std::shared_ptr<unsigned>(new unsigned(program), [generation=generation_](unsigned* p) { if (*p && Current(generation)) glDeleteProgram(*p); delete p; });
    auto e=std::unique_ptr<FPipelineEntry>(new FPipelineEntry); e->pipeline.reset(new FOpenGLPipeline(std::move(owner),generation_,d)); auto* result=e->pipeline.get(); pipelines_.push_back(std::move(e)); diagnostic.clear(); return result;
}

bool FOpenGLDevice::UpdateTextureAnisotropy(FRHITexture& texture, float value)
{
    auto* t=dynamic_cast<FTexture*>(&texture);
    if (!t || t->generation != generation_ || !Current(generation_) ||
        !GLEW_EXT_texture_filter_anisotropic) return false;
    GLint previous=0; glGetIntegerv(GL_TEXTURE_BINDING_2D,&previous);
    glBindTexture(GL_TEXTURE_2D,t->name);
    glTexParameterf(GL_TEXTURE_2D,GL_TEXTURE_MAX_ANISOTROPY_EXT,value);
    glBindTexture(GL_TEXTURE_2D,previous);
    return true;
}
bool FOpenGLDevice::DrainErrors() { return DrainGLErrors(); }
void FOpenGLDevice::GeometryLimits(int& uniforms, int& textures) const
{
    glGetIntegerv(GL_MAX_GEOMETRY_UNIFORM_COMPONENTS,&uniforms);
    glGetIntegerv(GL_MAX_GEOMETRY_TEXTURE_IMAGE_UNITS,&textures);
}
