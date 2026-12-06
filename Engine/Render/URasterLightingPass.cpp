#include "URasterLightingPass.h"

#include "FRenderQuality.h"
#include "FRenderScene.h"
#include "FRenderTarget.h"
#include "FPixelUnpackGuard.h"
#include "Shaders/RasterLightingShaders.h"
#include "Shaders/SharedLightingShaderSource.h"
#include "UHardwareGBuffer.h"
#include "FRHIDevice.h"
#include "FRHICommandList.h"
#include "FOpenGLDevice.h"
#include "FOpenGLCommandList.h"
#include "FOpenGLStateScope.h"

#include <GL/glew.h>

#include "stb_image.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <sstream>

namespace
{
constexpr int TextureUnitCount = 10;
constexpr int ShaderPointLightCapacity = 16;
constexpr int OpenGLErrorDrainLimit = 16;

std::uint64_t EnvironmentStamp(const std::string& path)
{
    if (path.empty()) return 0;
    std::error_code error;
    const auto stamp = std::filesystem::last_write_time(path, error);
    if (error) return 1;
    return static_cast<std::uint64_t>(stamp.time_since_epoch().count());
}

std::uint64_t LightOverflowSignature(const FRenderScene& scene,
                                     std::size_t retained)
{
    std::uint64_t hash = 1469598103934665603ull;
    auto mix = [&](const void* bytes, std::size_t count)
    {
        const unsigned char* data = static_cast<const unsigned char*>(bytes);
        for (std::size_t i = 0; i < count; ++i)
        {
            hash ^= data[i];
            hash *= 1099511628211ull;
        }
    };
    const std::size_t count = scene.pointLights.size();
    mix(&count, sizeof(count));
    mix(&retained, sizeof(retained));
    // Positions/radiances may animate every frame. The overflow condition is
    // stable while the submitted and retained counts are unchanged.
    return hash;
}

bool CollectError(const char* operation, std::string* diagnostic)
{
    const GLenum error = glGetError();
    if (error == GL_NO_ERROR) return true;
    if (diagnostic)
    {
        std::ostringstream stream;
        stream << operation << " produced OpenGL error 0x" << std::hex << error;
        *diagnostic = stream.str();
    }
    return false;
}

bool DrainPreexistingErrors(std::string* diagnostic)
{
    for (int attempt = 0; attempt < OpenGLErrorDrainLimit; ++attempt)
        if (glGetError() == GL_NO_ERROR) return true;
    if (diagnostic)
        *diagnostic = "HDRI upload could not drain the pre-existing OpenGL error queue";
    return false;
}

bool CollectUploadErrors(const char* operation, std::string* diagnostic)
{
    GLenum first = GL_NO_ERROR;
    bool drained = false;
    for (int attempt = 0; attempt < OpenGLErrorDrainLimit; ++attempt)
    {
        const GLenum error = glGetError();
        if (error == GL_NO_ERROR)
        {
            drained = true;
            break;
        }
        if (first == GL_NO_ERROR) first = error;
    }
    if (first == GL_NO_ERROR) return true;
    if (diagnostic)
    {
        std::ostringstream stream;
        stream << operation << " produced OpenGL error 0x" << std::hex << first;
        if (!drained) stream << " (error queue did not drain within "
                             << std::dec << OpenGLErrorDrainLimit << " reads)";
        *diagnostic = stream.str();
    }
    return false;
}
} // namespace

URasterLightingPass::~URasterLightingPass() noexcept
{
    Shutdown();
}

bool URasterLightingPass::Init(std::uint64_t contextGeneration,
                               std::string* diagnostic)
{
    if (IsReady() && contextGeneration_ == contextGeneration &&
        contextGeneration == ActiveRenderTargetContextGeneration()) return true;
    if (!compatibilityDevice_ || compatibilityDevice_->ContextGeneration() != contextGeneration)
        compatibilityDevice_ = std::make_shared<FOpenGLDevice>(contextGeneration);
    return Init(contextGeneration, *compatibilityDevice_, diagnostic);
}

bool URasterLightingPass::Init(std::uint64_t contextGeneration,
                               FRHIDevice& device, std::string* diagnostic)
{
    if (contextGeneration == 0 || contextGeneration != ActiveRenderTargetContextGeneration() ||
        device.ContextGeneration() != contextGeneration) {
        if (diagnostic) *diagnostic = "Raster lighting context generation does not match the active context";
        return false;
    }
    if (IsReady() && contextGeneration_ == contextGeneration) return true;
    if (contextGeneration_ != 0 && contextGeneration_ != contextGeneration) ForgetCurrentResources();
    FOpenGLStateScope restore;
    GLint fragmentUniformComponents = 0, geometryUniformComponents = 0, fragmentTextureUnits = 0;
    glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_COMPONENTS, &fragmentUniformComponents);
    glGetIntegerv(GL_MAX_GEOMETRY_UNIFORM_COMPONENTS, &geometryUniformComponents);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &fragmentTextureUnits);
    if (fragmentTextureUnits < TextureUnitCount || fragmentUniformComponents < 160 || geometryUniformComponents < 160) {
        if (diagnostic) *diagnostic = "Raster lighting requires 10 fragment texture units and sufficient GL3.3 uniforms";
        return false;
    }
    static const std::string lightingSource = SharedLightingShaderSource::BuildRasterLightingFragmentShader();
    FRHIGraphicsPipelineDesc desc;
    desc.vertexSource = RasterLightingShaders::FullscreenVertex;
    desc.fragmentSource = lightingSource.c_str();
    desc.colorFormats = {ERHIPixelFormat::RGBA16F, ERHIPixelFormat::RGBA16F};
    std::string error;
    if (!device.GetOrCreatePipeline(desc,error)) { if (diagnostic) *diagnostic=error; return false; }
    pointLightLimit_ = std::min(ShaderPointLightCapacity,
        std::max(1, (std::min(fragmentUniformComponents, geometryUniformComponents) - 64) / 6));
    stats_.pointLightLimit = static_cast<std::size_t>(pointLightLimit_);
    contextGeneration_ = contextGeneration;
    initialized_ = true;
    if (diagnostic) diagnostic->clear();
    return true;
}

bool URasterLightingPass::Resize(int width, int height,
                                 std::uint64_t contextGeneration,
                                 std::string* diagnostic)
{
    if (width <= 0 || height <= 0 || contextGeneration == 0 ||
        contextGeneration != ActiveRenderTargetContextGeneration())
    {
        if (diagnostic) *diagnostic = "Raster lighting rejected invalid output size/context";
        return false;
    }
    if (!Init(contextGeneration, diagnostic)) return false;
    if (framebuffer_ && width_ == width && height_ == height &&
        contextGeneration_ == contextGeneration)
        return true;

    FOpenGLStateScope restore;
    GLint maxTextureSize = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
    if (width > maxTextureSize || height > maxTextureSize)
    {
        if (diagnostic) *diagnostic = "Raster lighting output exceeds GL_MAX_TEXTURE_SIZE";
        return false;
    }
    FPixelUnpackGuard unpack;
    glActiveTexture(GL_TEXTURE0); // Captured by FOpenGLStateScope; never touch caller unit 10+.
    unsigned candidateFramebuffer = 0;
    unsigned candidateTextures[2] = {};
    glGenFramebuffers(1, &candidateFramebuffer);
    glGenTextures(2, candidateTextures);
    stats_.resourceAllocations += (candidateFramebuffer ? 1u : 0u) +
        (candidateTextures[0] ? 1u : 0u) + (candidateTextures[1] ? 1u : 0u);
    for (unsigned texture : candidateTextures)
    {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0,
                     GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, candidateFramebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, candidateTextures[0], 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1,
                           GL_TEXTURE_2D, candidateTextures[1], 0);
    const GLenum candidateDrawBuffers[2] = {
        GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    glDrawBuffers(2, candidateDrawBuffers);
    const bool complete = candidateFramebuffer && candidateTextures[0] &&
        candidateTextures[1] &&
        glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (!complete)
    {
        glDeleteTextures(2, candidateTextures);
        stats_.releasedResources += (candidateTextures[0] ? 1u : 0u) +
            (candidateTextures[1] ? 1u : 0u);
        if (candidateFramebuffer) { glDeleteFramebuffers(1, &candidateFramebuffer); ++stats_.releasedResources; }
        if (diagnostic) *diagnostic = "Raster lighting HDR framebuffer is incomplete";
        return false;
    }
    if (!CollectError("Raster lighting resize", diagnostic))
    {
        glDeleteTextures(2, candidateTextures);
        stats_.releasedResources += (candidateTextures[0] ? 1u : 0u) +
            (candidateTextures[1] ? 1u : 0u);
        glDeleteFramebuffers(1, &candidateFramebuffer);
        stats_.releasedResources += candidateFramebuffer ? 1u : 0u;
        return false;
    }
    if (environmentAmbientTexture_) { glDeleteTextures(1, &environmentAmbientTexture_); ++stats_.releasedResources; }
    if (unshadowedDirectTexture_) { glDeleteTextures(1, &unshadowedDirectTexture_); ++stats_.releasedResources; }
    if (framebuffer_) { glDeleteFramebuffers(1, &framebuffer_); ++stats_.releasedResources; }
    framebuffer_ = candidateFramebuffer;
    environmentAmbientTexture_ = candidateTextures[0];
    unshadowedDirectTexture_ = candidateTextures[1];
    width_ = width;
    height_ = height;
    ++resourceRevision_;
    ++stats_.outputAllocations;
    if (diagnostic) diagnostic->clear();
    return true;
}

bool URasterLightingPass::LoadEnvironmentTexture(
    const std::string& path, std::uint64_t contextGeneration,
    std::string* diagnostic)
{
    const std::uint64_t stamp = EnvironmentStamp(path);
    if (path == environmentPath_ && stamp == environmentStamp_)
        return true;
    if (path.empty())
    {
        const bool changed = environmentTexture_ != 0;
        if (environmentTexture_) { glDeleteTextures(1, &environmentTexture_); ++stats_.releasedResources; }
        environmentTexture_ = 0;
        environmentPath_.clear();
        environmentStamp_ = 0;
        if (changed) ++environmentRevision_;
        if (diagnostic) diagnostic->clear();
        return true;
    }

    stbi_set_flip_vertically_on_load(1);
    int width = 0, height = 0, channels = 0;
    float* pixels = stbi_loadf(path.c_str(), &width, &height, &channels, 3);
    if (!pixels)
    {
        const bool changed = environmentTexture_ != 0;
        const std::string warning = std::string("Raster lighting could not load HDRI '") +
            path + "': " + stbi_failure_reason();
        std::fprintf(stderr, "[Renderer] warning: %s; using the procedural sky\n",
                     warning.c_str());
        if (environmentTexture_) { glDeleteTextures(1, &environmentTexture_); ++stats_.releasedResources; }
        environmentTexture_ = 0;
        environmentPath_ = path;
        environmentStamp_ = stamp;
        if (changed) ++environmentRevision_;
        if (diagnostic) diagnostic->clear();
        return true; // invalid environment image selects the procedural gradient
    }

    if (!DrainPreexistingErrors(diagnostic))
    {
        stbi_image_free(pixels);
        ++stats_.environmentTextureUploadFailures;
        return false;
    }
    FPixelUnpackGuard unpack;
    glActiveTexture(GL_TEXTURE0);
    unsigned candidate = 0;
    glGenTextures(1, &candidate);
    stats_.resourceAllocations += candidate ? 1u : 0u;
    glBindTexture(GL_TEXTURE_2D, candidate);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB16F, width, height, 0,
                 GL_RGB, GL_FLOAT, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    stbi_image_free(pixels);

    const bool injectedFailure = failNextEnvironmentTextureUploadForTesting_;
    failNextEnvironmentTextureUploadForTesting_ = false;
    if (injectedFailure || !candidate ||
        !CollectUploadErrors("HDRI texture upload", diagnostic))
    {
        if (candidate) { glDeleteTextures(1, &candidate); ++stats_.releasedResources; }
        if (injectedFailure && diagnostic)
            *diagnostic = "Injected HDRI texture upload failure";
        ++stats_.environmentTextureUploadFailures;
        return false;
    }

    const unsigned previous = environmentTexture_;
    environmentTexture_ = candidate;
    environmentPath_ = path;
    environmentStamp_ = stamp;
    ++environmentRevision_;
    if (previous) { glDeleteTextures(1, &previous); ++stats_.releasedResources; }
    ++stats_.environmentTextureUploads;
    (void)contextGeneration;
    if (diagnostic) diagnostic->clear();
    return true;
}

bool URasterLightingPass::PrepareEnvironment(
    const FRenderScene& scene, std::uint64_t contextGeneration,
    std::string* diagnostic)
{
    if (!Init(contextGeneration, diagnostic)) return false;
    FOpenGLStateScope restore;
    return LoadEnvironmentTexture(scene.environment.skyPath,
                                  contextGeneration, diagnostic);
}

bool URasterLightingPass::Render(const FRenderScene& scene,
                                 const FRenderQuality& quality,
                                 const UHardwareGBuffer& gbuffer,
                                 std::uint64_t contextGeneration,
                                 FRasterLightingOutput& output,
                                 std::string* diagnostic)
{
    if (contextGeneration == 0 || contextGeneration != ActiveRenderTargetContextGeneration()) {
        output = {};
        if (diagnostic) *diagnostic = "Raster lighting context generation does not match the active context";
        return false;
    }
    if (!Init(contextGeneration, diagnostic)) { output = {}; return false; }
    if (!compatibilityDevice_ || compatibilityDevice_->ContextGeneration() != contextGeneration)
        compatibilityDevice_ = std::make_shared<FOpenGLDevice>(contextGeneration);
    FOpenGLCommandList commands(contextGeneration);
    return Render(scene, quality, gbuffer, contextGeneration, output, *compatibilityDevice_, commands, diagnostic);
}

bool URasterLightingPass::Render(const FRenderScene& scene,
                                 const FRenderQuality& quality,
                                 const UHardwareGBuffer& gbuffer,
                                 std::uint64_t contextGeneration,
                                 FRasterLightingOutput& output,
                                 FRHIDevice& device,
                                 FRHICommandList& commands,
                                 std::string* diagnostic)
{
    output = {};
    if (device.ContextGeneration() != contextGeneration || !gbuffer.IsComplete() ||
        gbuffer.ContextGeneration() != contextGeneration ||
        !Resize(gbuffer.Width(), gbuffer.Height(), contextGeneration, diagnostic)) return false;
    if (!PrepareEnvironment(scene, contextGeneration, diagnostic)) return false;

    static const std::string lightingSource = SharedLightingShaderSource::BuildRasterLightingFragmentShader();
    FRHIGraphicsPipelineDesc pipelineDesc;
    pipelineDesc.vertexSource = RasterLightingShaders::FullscreenVertex;
    pipelineDesc.fragmentSource = lightingSource.c_str();
    pipelineDesc.colorFormats = { ERHIPixelFormat::RGBA16F, ERHIPixelFormat::RGBA16F };
    std::string error;
    FRHIGraphicsPipeline* pipeline = device.GetOrCreatePipeline(pipelineDesc, error);
    if (!pipeline) { if (diagnostic) *diagnostic = error; return false; }
    FRHIRenderPassDesc pass;
    pass.framebuffer = framebuffer_;
    pass.width = width_; pass.height = height_;
    commands.BeginRenderPass(pass);
    commands.SetPipeline(*pipeline);
    const char* samplers[] = {"uPositionCoverage", "uGeometricNormal", "uShadingNormalModel", "uAlbedoShininess",
        "uSpecularMirror", "uIdentity", "uPrecomputedLighting", "uEmissive", "uDepth", "uSky"};
    for (unsigned i=0; i<8; ++i) {
        FRHITexture* texture=gbuffer.TextureResource(static_cast<EHardwareGBufferSemantic>(i));
        if (!texture) { commands.EndRenderPass(); if (diagnostic) *diagnostic = "Raster lighting missing G-buffer texture"; return false; }
        commands.SetTexture(i,*texture);
    }
    if (!gbuffer.DepthResource()) { commands.EndRenderPass(); if (diagnostic) *diagnostic = "Raster lighting missing depth texture"; return false; }
    commands.SetTexture(8,*gbuffer.DepthResource());
    FOpenGLExternalTexture sky(FRHITextureDesc{}, environmentTexture_);
    commands.SetTexture(9,sky);
    for (int i=0; i<TextureUnitCount; ++i) commands.SetUniform(pipeline->UniformLocation(samplers[i]),i);
    auto set = [&](const char* name, const auto& value) { commands.SetUniform(pipeline->UniformLocation(name),value); };
    set("uHasSky",environmentTexture_ ? 1 : 0);
    set("uDepthView",quality.depthView ? 1 : 0);
    set("uEye",scene.camera.eye);
    set("uCameraRight",scene.camera.right);
    set("uCameraUp",scene.camera.up);
    set("uCameraBackward",scene.camera.backward);
    set("uFrustum",glm::vec4(scene.camera.left,scene.camera.rightPlane,scene.camera.bottom,scene.camera.top));
    set("uNearDistance",std::max(scene.camera.nearDistance,0.0001f));
    set("uEnvironmentTint",scene.environment.tint);
    set("uSkyHorizon",scene.environment.horizon);
    set("uSkyZenith",scene.environment.zenith);
    set("uSkyExponent",scene.environment.exponent);
    set("uAmbientStrength",quality.ambientStrength);
    const int lightCount = std::min<int>(pointLightLimit_,
        static_cast<int>(scene.pointLights.size()));
    stats_.uploadedPointLights = static_cast<std::size_t>(lightCount);
    stats_.truncatedPointLights = scene.pointLights.size() -
        static_cast<std::size_t>(lightCount);
    if (stats_.truncatedPointLights)
    {
        const std::uint64_t signature = LightOverflowSignature(
            scene, static_cast<std::size_t>(lightCount));
        if (overflowWarnings_.insert(signature).second)
        {
            std::fprintf(stderr,
                "[Renderer] warning: %zu point lights exceed the GL3.3 raster limit %d; truncating deterministically\n",
                scene.pointLights.size(), pointLightLimit_);
            ++stats_.overflowWarnings;
        }
    }
    set("uPointLightCount",lightCount);
    for (int i=0; i<lightCount; ++i) {
        const std::string positionName="uPointLightPositions["+std::to_string(i)+"]";
        const std::string sourceName="uPointLightSources["+std::to_string(i)+"]";
        set(positionName.c_str(),scene.pointLights[static_cast<std::size_t>(i)].worldPosition);
        set(sourceName.c_str(),scene.pointLights[static_cast<std::size_t>(i)].sourceIntensity);
    }
    commands.Draw(3);
    commands.EndRenderPass();
    if (!commands.CheckError("Raster lighting pass",error)) { if (diagnostic) *diagnostic=error; return false; }
    ++stats_.lightingPasses;
    output.valid=true;
    output.environmentAmbientTarget={static_cast<std::uint64_t>(environmentAmbientTexture_),width_,height_,true};
    output.unshadowedDirectTarget={static_cast<std::uint64_t>(unshadowedDirectTexture_),width_,height_,true};
    output.emissiveTarget={static_cast<std::uint64_t>(gbuffer.Texture(EHardwareGBufferSemantic::Emissive)),width_,height_,true};
    if (diagnostic) diagnostic->clear();
    return true;
}

void URasterLightingPass::Shutdown() noexcept
{
    if (contextGeneration_ != 0 &&
        contextGeneration_ == ActiveRenderTargetContextGeneration())
        DeleteCurrentResources();
    else
        ForgetCurrentResources();
    compatibilityDevice_.reset();
}

void URasterLightingPass::DeleteCurrentResources() noexcept
{
    if (environmentTexture_) { glDeleteTextures(1, &environmentTexture_); ++stats_.releasedResources; }
    if (environmentAmbientTexture_) { glDeleteTextures(1, &environmentAmbientTexture_); ++stats_.releasedResources; }
    if (unshadowedDirectTexture_) { glDeleteTextures(1, &unshadowedDirectTexture_); ++stats_.releasedResources; }
    if (framebuffer_) { glDeleteFramebuffers(1, &framebuffer_); ++stats_.releasedResources; }
    ForgetCurrentResources();
}

std::uint64_t URasterLightingPass::ResourceIdentity() const
{
    std::uint64_t value = 1469598103934665603ull;
    for (unsigned name : {framebuffer_,
                          environmentAmbientTexture_, unshadowedDirectTexture_,
                          environmentTexture_})
        value = (value ^ name) * 1099511628211ull;
    return value;
}

void URasterLightingPass::ForgetCurrentResources() noexcept
{
    initialized_ = false;
    framebuffer_ = 0;
    environmentAmbientTexture_ = 0;
    unshadowedDirectTexture_ = 0;
    environmentTexture_ = 0;
    width_ = height_ = 0;
    contextGeneration_ = 0;
    environmentPath_.clear();
    environmentStamp_ = 0;
    pointLightLimit_ = 0;
    overflowWarnings_.clear();
}
