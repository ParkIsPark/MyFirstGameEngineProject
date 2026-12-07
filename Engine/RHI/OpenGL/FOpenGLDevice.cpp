#include "FOpenGLDevice.h"
#include "FGlobalShaderMap.h"
#include "RenderingThread.h"
#include <cassert>
#include "FOpenGLPipeline.h"
#include "FRenderTarget.h"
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
    FBuffer(GLuint n, std::size_t s, std::uint64_t g, ERHIBufferUsage u) : FRHIBuffer(s), name(n), generation(g), usage(u), capacity(s) {}
    ~FBuffer() override { if (name && Current(generation)) glDeleteBuffers(1, &name); }
    unsigned NativeHandle() const override { return name; }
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
FOpenGLPipeline::FOpenGLPipeline(std::shared_ptr<unsigned> p, std::uint64_t g, const FRHIGraphicsPipelineDesc& d)
    : owner(std::move(p)), program(*owner), generation(g), desc(d), vertex(d.vertexSource ? d.vertexSource : ""), geometry(d.geometrySource ? d.geometrySource : ""), fragment(d.fragmentSource ? d.fragmentSource : "")
{ desc.vertexSource = vertex.c_str(); desc.geometrySource = d.geometrySource ? geometry.c_str() : nullptr; desc.fragmentSource = d.fragmentSource ? fragment.c_str() : nullptr; }
FOpenGLPipeline::~FOpenGLPipeline() = default;
int FOpenGLPipeline::UniformLocation(const char* name) const { return glGetUniformLocation(program, name); }
struct FOpenGLDevice::FPipelineEntry { std::unique_ptr<FOpenGLPipeline> pipeline; };
FOpenGLDevice::FOpenGLDevice(std::uint64_t generation) : generation_(generation) {}
FOpenGLDevice::~FOpenGLDevice() { assert(IsInRenderingThread()); }
glm::mat4 FOpenGLDevice::ClipSpaceCorrectionMatrix()
{
    glm::mat4 correction(1.0f);
    correction[0][0] = -1.0f; correction[1][1] = -1.0f; correction[3][3] = -1.0f;
    return correction;
}
glm::mat4 FOpenGLDevice::ClipSpaceCorrection() const { return ClipSpaceCorrectionMatrix(); }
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
    for (GLint i=0;i<count;++i) {
        GLsizei length=0; GLint size=0; GLenum type=0;
        glGetActiveUniform(pipeline->program,static_cast<GLuint>(i),maxLength,&length,&size,&type,name.data());
        std::string uniform(name.data(),static_cast<std::size_t>(length));
        const GLint location=glGetUniformLocation(pipeline->program,uniform.c_str());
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
        case EShaderParameterType::Vec3:return actual==GL_FLOAT_VEC3 && size==1;
        case EShaderParameterType::Vec4:return actual==GL_FLOAT_VEC4;
        case EShaderParameterType::Mat3:return actual==GL_FLOAT_MAT3;
        case EShaderParameterType::Mat4:return actual==GL_FLOAT_MAT4;
        case EShaderParameterType::Vec3Array:return actual==GL_FLOAT_VEC3;
        } return false;
    };
    layout.bindings.clear(); std::string errors, warnings;
    for (const auto& field:fields) {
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
    GLint prior=0; glGetIntegerv(GL_CURRENT_PROGRAM,&prior); glUseProgram(pipeline->program);
    for(const auto& a:active) if(a.type==GL_SAMPLER_2D || a.type==GL_UNSIGNED_INT_SAMPLER_2D || a.type==GL_INT_SAMPLER_2D || a.type==GL_SAMPLER_CUBE) glUniform1i(a.location,static_cast<GLint>(a.unit));
    glUseProgram(static_cast<GLuint>(prior)); diagnostic=warnings; return true;
}
std::unique_ptr<FRHITexture> FOpenGLDevice::CreateTexture(const FRHITextureDesc& d)
{ assert(IsInRenderingThread());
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
FRHIGraphicsPipeline* FOpenGLDevice::GetOrCreatePipeline(const FRHIGraphicsPipelineDesc& d, std::string& diagnostic)
{ assert(IsInRenderingThread());
    if (!Current(generation_) || !d.vertexSource) { diagnostic="invalid context or vertex source"; return nullptr; }
    for (auto& e : pipelines_) {
        auto& p=*e->pipeline; auto& q=p.desc;
        if (p.vertex == d.vertexSource && bool(q.geometrySource)==bool(d.geometrySource) && (!d.geometrySource || p.geometry == d.geometrySource) && bool(q.fragmentSource)==bool(d.fragmentSource) && (!d.fragmentSource || p.fragment == d.fragmentSource)
            && q.depthTest==d.depthTest && q.depthWrite==d.depthWrite && q.blend==d.blend && q.depthCompare==d.depthCompare
            && q.colorWriteMask==d.colorWriteMask && q.polygonMode==d.polygonMode && q.cullMode==d.cullMode && q.frontFace==d.frontFace
            && q.permutationId==d.permutationId && EqualLayout(q.vertexLayout,d.vertexLayout) && EqualLayout(q.instanceLayout,d.instanceLayout) && q.colorFormats==d.colorFormats && q.depthFormat==d.depthFormat) return &p;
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
