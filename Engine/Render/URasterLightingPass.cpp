#include "RenderCommand.h"
#include "URasterLightingPass.h"

#include "FRenderQuality.h"
#include "FRenderScene.h"
#include "FRenderTarget.h"
#include "Shaders/RasterLightingShaders.h"
#include "Shaders/SharedLightingShaderSource.h"
#include "UHardwareGBuffer.h"
#include "FRHIDevice.h"
#include "FRHICommandList.h"
#include "FGlobalShaderMap.h"


#include "stb_image.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>

namespace
{
constexpr int TextureUnitCount = 10;
constexpr int ShaderPointLightCapacity = 16;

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

} // namespace

URasterLightingPass::~URasterLightingPass() noexcept
{
    Shutdown();
}

bool URasterLightingPass::Init(std::uint64_t contextGeneration,
                               FRHIDevice& device, std::string* diagnostic)
{
    if (contextGeneration == 0 || !device.IsContextActive() ||
        device.ContextGeneration() != contextGeneration) {
        if (diagnostic) *diagnostic = "Raster lighting context generation does not match the active context";
        return false;
    }
    if (IsReady() && contextGeneration_ == contextGeneration && device_ == &device) return true;
    if (IsReady()) Shutdown();
    if (contextGeneration_ != 0 && contextGeneration_ != contextGeneration) ForgetCurrentResources();
    int uniformComponents = 0, textureUnits = 0;
    device.RasterLightingLimits(uniformComponents, textureUnits);
    if (textureUnits < TextureUnitCount || uniformComponents < 160) {
        if (diagnostic) *diagnostic = "Raster lighting requires 10 fragment texture units and sufficient uniforms";
        return false;
    }
    std::string error; auto* map=device.GlobalShaderMap();
    if (!map || !map->Init(device,error) || !TShaderRef<FLightingShader>(*map)) { if (diagnostic) *diagnostic=error.empty() ? "Raster lighting shader unavailable" : error; return false; }
    pointLightLimit_ = std::min(ShaderPointLightCapacity, std::max(1, (uniformComponents - 64) / 6));
    stats_.pointLightLimit = static_cast<std::size_t>(pointLightLimit_);
    contextGeneration_ = contextGeneration;
    device_ = &device;
    initialized_ = true;
    if (diagnostic) diagnostic->clear();
    return true;
}

bool URasterLightingPass::Resize(int width, int height,
                                 std::uint64_t contextGeneration,
                                 std::string* diagnostic)
{
    if (width <= 0 || height <= 0 || !device_ || !device_->IsContextActive() ||
        contextGeneration != contextGeneration_ || device_->ContextGeneration() != contextGeneration)
    {
        if (diagnostic) *diagnostic = "Raster lighting rejected invalid output size/context";
        return false;
    }
    if (environmentAmbientTexture_ && unshadowedDirectTexture_ && width_ == width && height_ == height)
        return true;
    int attachments=0, drawBuffers=0, maxTextureSize=0;
    device_->RenderTargetLimits(attachments, drawBuffers, maxTextureSize);
    if (width > maxTextureSize || height > maxTextureSize || attachments < 2 || drawBuffers < 2) {
        if (diagnostic) *diagnostic = "Raster lighting output exceeds device limits";
        return false;
    }
    FRHITextureDesc desc;
    desc.width=width; desc.height=height; desc.format=ERHIPixelFormat::RGBA16F; desc.renderTarget=true;
    auto ambient=device_->CreateTexture(desc);
    auto direct=device_->CreateTexture(desc);
    stats_.resourceAllocations += (ambient ? 1u : 0u) + (direct ? 1u : 0u);
    if (!ambient || !direct) {
        stats_.releasedResources += (ambient ? 1u : 0u) + (direct ? 1u : 0u);
        if (diagnostic) *diagnostic = "Raster lighting output allocation failed";
        return false;
    }
    stats_.releasedResources += (environmentAmbientTexture_ ? 1u : 0u) + (unshadowedDirectTexture_ ? 1u : 0u);
    environmentAmbientTexture_=std::move(ambient);
    unshadowedDirectTexture_=std::move(direct);
    width_ = width;
    height_ = height;
    ++resourceRevision_;
    ++stats_.outputAllocations;
    if (diagnostic) diagnostic->clear();
    return true;
}

void URasterLightingPass::ReleaseOutputs()
{
    const auto released = (environmentAmbientTexture_ ? 1u : 0u) + (unshadowedDirectTexture_ ? 1u : 0u);
    if (!released) return;
    environmentAmbientTexture_.reset();
    unshadowedDirectTexture_.reset();
    stats_.releasedResources += released;
    width_ = height_ = 0;
    ++resourceRevision_;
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
        const bool changed = bool(environmentTexture_);
        if (environmentTexture_) { environmentTexture_.reset(); ++stats_.releasedResources; }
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
        const bool changed = bool(environmentTexture_);
        const std::string warning = std::string("Raster lighting could not load HDRI '") +
            path + "': " + stbi_failure_reason();
        std::fprintf(stderr, "[Renderer] warning: %s; using the procedural sky\n",
                     warning.c_str());
        if (environmentTexture_) { environmentTexture_.reset(); ++stats_.releasedResources; }
        environmentPath_ = path;
        environmentStamp_ = stamp;
        if (changed) ++environmentRevision_;
        if (diagnostic) diagnostic->clear();
        return true; // invalid environment image selects the procedural gradient
    }

    FRHITextureDesc desc;
    desc.width = width; desc.height = height; desc.format = ERHIPixelFormat::RGB16F;
    desc.minFilter = desc.magFilter = ERHITextureFilter::Linear;
    desc.addressU = ERHITextureAddress::Repeat;
    desc.addressV = ERHITextureAddress::ClampToEdge;
    desc.initialData = pixels;
    auto candidate = device_->CreateTexture(desc);
    stbi_image_free(pixels);
    stats_.resourceAllocations += candidate ? 1u : 0u;
    const bool injectedFailure = failNextEnvironmentTextureUploadForTesting_;
    failNextEnvironmentTextureUploadForTesting_ = false;
    if (injectedFailure || !candidate)
    {
        if (candidate) { candidate.reset(); ++stats_.releasedResources; }
        if (diagnostic) *diagnostic = injectedFailure ? "Injected HDRI texture upload failure" : "HDRI texture upload failed";
        ++stats_.environmentTextureUploadFailures;
        return false;
    }
    if (environmentTexture_) { environmentTexture_.reset(); ++stats_.releasedResources; }
    environmentTexture_ = std::move(candidate);
    environmentPath_ = path;
    environmentStamp_ = stamp;
    ++environmentRevision_;
    ++stats_.environmentTextureUploads;
    (void)contextGeneration;
    if (diagnostic) diagnostic->clear();
    return true;
}

bool URasterLightingPass::PrepareEnvironment(
    const FRenderScene& scene, std::uint64_t contextGeneration,
    std::string* diagnostic)
{
    if (!device_ || !device_->IsContextActive() || contextGeneration_ != contextGeneration) {
        if (diagnostic) *diagnostic = "Raster lighting is not initialized for this context";
        return false;
    }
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
    if (!device_ || !device_->IsContextActive() || contextGeneration_ != contextGeneration) {
        output = {};
        if (diagnostic) *diagnostic = "Raster lighting is not initialized for this context";
        return false;
    }
    auto commands=device_->CreateCommandList();
    if (!commands) { output = {}; if (diagnostic) *diagnostic = "Raster lighting command list unavailable"; return false; }
    const bool ok=Render(scene, quality, gbuffer, contextGeneration, output, *device_, *commands, diagnostic);
    if (ok) { // Legacy GL callers and ray tests consume native texture names.
        output.environmentAmbientTarget.identity=EnvironmentAmbientTexture();
        output.unshadowedDirectTarget.identity=UnshadowedDirectTexture();
        output.emissiveTarget.identity=gbuffer.TextureResource(EHardwareGBufferSemantic::Emissive)->NativeHandle();
    }
    return ok;
}

bool URasterLightingPass::Render(const FRenderScene& scene,
                                 const FRenderQuality& quality,
                                 const UHardwareGBuffer& gbuffer,
                                 std::uint64_t contextGeneration,
                                 FRasterLightingOutput& output,
                                 FRHIDevice& device,
                                 FRHICommandList& commands,
                                 std::string* diagnostic,
                                 const FPointShadowParameters* shadow,
                                 ERasterLightingStage stage, FRHITexture* sceneColor)
{
    output = {};
    if (device_ != &device || device.ContextGeneration() != contextGeneration || !gbuffer.IsComplete() ||
        gbuffer.ContextGeneration() != contextGeneration) return false;
    if (stage == ERasterLightingStage::Combined) {
        if (!Resize(gbuffer.Width(), gbuffer.Height(), contextGeneration, diagnostic)) return false;
    } else if (!sceneColor || sceneColor->Desc().width != gbuffer.Width() || sceneColor->Desc().height != gbuffer.Height()) {
        if (diagnostic) *diagnostic = "Raster lighting stage rejected invalid scene color size";
        return false;
    }
    if (!PrepareEnvironment(scene, contextGeneration, diagnostic)) return false;

    auto* map=device.GlobalShaderMap();
    std::string error;
    if (!map || !map->Init(device,error)) { if (diagnostic) *diagnostic=error.empty() ? "Raster lighting shader map unavailable" : error; return false; }
    const std::uint32_t permutation = stage == ERasterLightingStage::Indirect ? 1u
        : stage == ERasterLightingStage::Direct ? 2u : 0u;
    const auto* shader=map->Find(FLightingShader::StaticType(),permutation,&error);
    if (!shader || !shader->pipeline || (stage != ERasterLightingStage::Combined && !sceneColor)) {
        if (diagnostic) *diagnostic=error.empty() ? "Raster lighting shader or target unavailable" : error; return false;
    }
    FRHIRenderPassDesc pass; pass.width=gbuffer.Width(); pass.height=gbuffer.Height();
    if (stage == ERasterLightingStage::Combined)
        pass.colors={{environmentAmbientTexture_.get(),ERHILoadOp::DontCare},{unshadowedDirectTexture_.get(),ERHILoadOp::DontCare}};
    else pass.colors={{sceneColor,stage == ERasterLightingStage::Direct ? ERHILoadOp::Load : ERHILoadOp::DontCare}};
    commands.BeginRenderPass(pass); commands.SetPipeline(*shader->pipeline);
    FLightingShader::FParameters params;
    if (shadow) params.shadow=*shadow;
    params.uPositionCoverage=gbuffer.TextureResource(EHardwareGBufferSemantic::PositionCoverage);
    params.uGeometricNormal=gbuffer.TextureResource(EHardwareGBufferSemantic::GeometricNormal);
    params.uShadingNormalModel=gbuffer.TextureResource(EHardwareGBufferSemantic::ShadingNormalModel);
    params.uAlbedoShininess=gbuffer.TextureResource(EHardwareGBufferSemantic::AlbedoShininess);
    params.uSpecularMirror=gbuffer.TextureResource(EHardwareGBufferSemantic::SpecularMirror);
    params.uIdentity=gbuffer.TextureResource(EHardwareGBufferSemantic::Identity);
    params.uPrecomputedLighting=gbuffer.TextureResource(EHardwareGBufferSemantic::PrecomputedLighting);
    params.uEmissive=gbuffer.TextureResource(EHardwareGBufferSemantic::Emissive);
    params.uDepth=gbuffer.DepthResource();
    if (!params.uPositionCoverage || !params.uGeometricNormal || !params.uShadingNormalModel || !params.uAlbedoShininess || !params.uSpecularMirror || !params.uPrecomputedLighting || !params.uEmissive || !params.uDepth) { commands.EndRenderPass(); if(diagnostic) *diagnostic="Raster lighting missing G-buffer texture"; return false; }
    params.uSky=environmentTexture_.get();
    params.uHasSky=environmentTexture_ ? 1 : 0; params.uDepthView=quality.depthView ? 1 : 0;
    params.uEye=scene.camera.eye; params.uCameraRight=scene.camera.right; params.uCameraUp=scene.camera.up; params.uCameraBackward=scene.camera.backward;
    params.uFrustum=glm::vec4(scene.camera.left,scene.camera.rightPlane,scene.camera.bottom,scene.camera.top);
    params.uNearDistance=std::max(scene.camera.nearDistance,0.0001f); params.uEnvironmentTint=scene.environment.tint;
    params.uSkyHorizon=scene.environment.horizon; params.uSkyZenith=scene.environment.zenith;
    params.uSkyExponent=scene.environment.exponent; params.uAmbientStrength=quality.ambientStrength;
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
    params.uPointLightCount=lightCount;
    for (int i=0;i<lightCount;++i) {
        params.uPointLightPositions[i]=scene.pointLights[static_cast<std::size_t>(i)].worldPosition;
        params.uPointLightSources[i]=scene.pointLights[static_cast<std::size_t>(i)].sourceIntensity;
    }
    commands.SetParameters(*shader->pipeline,&params,shader->layout);
    commands.Draw(3);
    commands.EndRenderPass();
    if (!commands.CheckError("Raster lighting pass",error)) { if (diagnostic) *diagnostic=error; return false; }
    ++stats_.lightingPasses;
    if (stage == ERasterLightingStage::Combined) {
        output.valid=true;
        output.environmentAmbientTarget={0,width_,height_,true};
        output.unshadowedDirectTarget={0,width_,height_,true};
        output.emissiveTarget={0,width_,height_,true};
    }
    if (diagnostic) diagnostic->clear();
    return true;
}

void URasterLightingPass::Shutdown() noexcept
{
    if (IsRenderingThreadRunning() && !IsInRenderingThread()) {
        EnqueueRenderCommand("ReleaseRasterLighting", [this] { Shutdown(); });
        FlushRenderingCommands();
        return;
    }
    if (contextGeneration_ != 0 && device_ && device_->IsContextActive() &&
        contextGeneration_ == device_->ContextGeneration())
        DeleteCurrentResources();
    else
        ForgetCurrentResources();
}

void URasterLightingPass::DeleteCurrentResources() noexcept
{
    if (environmentTexture_) { environmentTexture_.reset(); ++stats_.releasedResources; }
    if (environmentAmbientTexture_) { environmentAmbientTexture_.reset(); ++stats_.releasedResources; }
    if (unshadowedDirectTexture_) { unshadowedDirectTexture_.reset(); ++stats_.releasedResources; }
    ForgetCurrentResources();
}

std::uint64_t URasterLightingPass::ResourceIdentity() const
{
    std::uint64_t value = 1469598103934665603ull;
    for (const FRHITexture* texture : {environmentAmbientTexture_.get(), unshadowedDirectTexture_.get(), environmentTexture_.get()})
        value = (value ^ (texture ? texture->ResourceId() : 0)) * 1099511628211ull;
    return value;
}

void URasterLightingPass::ForgetCurrentResources() noexcept
{
    initialized_ = false;
    environmentAmbientTexture_.reset();
    unshadowedDirectTexture_.reset();
    environmentTexture_.reset();
    device_ = nullptr;
    width_ = height_ = 0;
    contextGeneration_ = 0;
    environmentPath_.clear();
    environmentStamp_ = 0;
    pointLightLimit_ = 0;
    overflowWarnings_.clear();
}
