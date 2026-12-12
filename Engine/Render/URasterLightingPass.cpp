#include "RenderCommand.h"
#include "URasterLightingPass.h"

#include "FRenderQuality.h"
#include "FRenderScene.h"
#include "EShadingModel.h"
#include "UHardwareGBuffer.h"
#include "FRHIDevice.h"
#include "FRHICommandList.h"
#include "FGlobalShaderMap.h"
#include "../RHI/Vulkan/FVulkanDevice.h"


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
    if (!map || !map->Init(device,error) || !TShaderRef<FLightingShader>(*map, static_cast<std::uint32_t>(ERasterLightingStage::Indirect))) { if (diagnostic) *diagnostic=error.empty() ? "Raster lighting shader unavailable" : error; return false; }
    pointLightLimit_ = std::min(ShaderPointLightCapacity, std::max(1, (uniformComponents - 64) / 6));
    stats_.pointLightLimit = static_cast<std::size_t>(pointLightLimit_);
    contextGeneration_ = contextGeneration;
    device_ = &device;
    initialized_ = true;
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
    // Keep the raw sky sampling at LOD 0. The IBL compute binding enables trilinear sampling.
    desc.generateMipmaps = dynamic_cast<FVulkanDevice*>(device_) != nullptr;
    auto candidate = device_->CreateTexture(desc);
    if (!candidate && desc.generateMipmaps) {
        desc.generateMipmaps = false;
        candidate = device_->CreateTexture(desc);
    }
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
    std::string* diagnostic, bool prepareIBL)
{
    if (!device_ || !device_->IsContextActive() || contextGeneration_ != contextGeneration) {
        if (diagnostic) *diagnostic = "Raster lighting is not initialized for this context";
        return false;
    }
    if (!LoadEnvironmentTexture(scene.environment.skyPath, contextGeneration, diagnostic)) return false;
    if (dynamic_cast<FVulkanDevice*>(device_)) {
        if (ibl_.SetSource(environmentTexture_.get(), scene.environment)) iblFallbackReason_.clear();
        if (prepareIBL && scene.shadingModel == ERenderShadingModel::Pbr &&
            !ibl_.Textures().prefiltered && iblFallbackReason_.empty()) {
            // Isolate recoverable bake command errors from the frame's graphics commands.
            if (failNextIBLBakeForTesting_) {
                failNextIBLBakeForTesting_ = false;
                iblFallbackReason_ = "Injected IBL bake failure";
            } else if (auto commands = device_->CreateCommandList()) {
                if (!ibl_.Prepare(*device_, *commands, environmentTexture_.get(), iblFallbackReason_) &&
                    iblFallbackReason_.empty())
                    iblFallbackReason_ = "IBL precompute failed";
            } else {
                iblFallbackReason_ = "IBL command list unavailable";
            }
            if (!iblFallbackReason_.empty())
                std::fprintf(stderr, "[Renderer] IBL using the unfiltered sky: %s\n", iblFallbackReason_.c_str());
        }
    }
    if (diagnostic) diagnostic->clear();
    return true;
}

FRasterLightingPassStats URasterLightingPass::Stats() const
{
    auto stats = stats_;
    stats.resourceAllocations += ibl_.Allocations();
    stats.releasedResources += ibl_.Releases();
    return stats;
}

bool URasterLightingPass::Render(const FRenderScene& scene, const FRenderQuality& quality,
                                 const UHardwareGBuffer& gbuffer, FRHITexture& target,
                                 FRHIDevice& device, FRHICommandList& commands, ERasterLightingStage stage,
                                 std::string* diagnostic, const FShadowParameters* shadow,
                                 FRHITexture* shadowMask, FRHITexture* giRadiance, bool hasRayReflections)
{
    if (device_ != &device || device.ContextGeneration() != contextGeneration_ ||
        !gbuffer.IsComplete() || gbuffer.ContextGeneration() != contextGeneration_ ||
        target.Desc().width != gbuffer.Width() || target.Desc().height != gbuffer.Height()) {
        if (diagnostic) *diagnostic = "Raster lighting stage rejected invalid inputs/context";
        return false;
    }
    if (!PrepareEnvironment(scene, contextGeneration_, diagnostic, true)) return false;

    auto* map=device.GlobalShaderMap();
    std::string error;
    if (!map || !map->Init(device,error)) { if (diagnostic) *diagnostic=error.empty() ? "Raster lighting shader map unavailable" : error; return false; }
    const bool useGI = stage == ERasterLightingStage::Indirect && giRadiance &&
        giRadiance->Desc().width == gbuffer.Width() && giRadiance->Desc().height == gbuffer.Height();
    using Domain = TShaderPermutationDomain<FLightingShader>;
    auto permutation = useGI ? Domain::IndirectWithGI : static_cast<std::uint32_t>(stage);
    if (stage == ERasterLightingStage::SunProjection)
        permutation = static_cast<std::uint32_t>(ERasterLightingStage::ShadowProjection);
    else if (scene.shadingModel == ERenderShadingModel::Pbr && stage != ERasterLightingStage::ShadowProjection) {
        if (dynamic_cast<FVulkanDevice*>(&device)) permutation |= Domain::Pbr;
        else WarnOpenGLPbrFallback();
    }
    TShaderRef<FLightingShader> shader(*map, permutation, &error);
    if (!shader) {
        if (diagnostic) *diagnostic=error.empty() ? "Raster lighting shader or target unavailable" : error; return false;
    }
    FRHIRenderPassDesc pass; pass.width=gbuffer.Width(); pass.height=gbuffer.Height();
    const bool additive = stage == ERasterLightingStage::Direct;
    pass.colors = {{&target, additive ? ERHILoadOp::Load : ERHILoadOp::DontCare}};
    commands.BeginRenderPass(pass); commands.SetPipeline(shader.Pipeline());
    FLightingShader::FParameters params;
    if (shadow) params.shadow=*shadow;
    if (stage != ERasterLightingStage::ShadowProjection) params.shadow.uShadowCube = nullptr;
    if (stage != ERasterLightingStage::SunProjection && stage != ERasterLightingStage::Direct)
        params.shadow.uSunShadow = nullptr;
    params.uProjectSun = stage == ERasterLightingStage::SunProjection;
    params.uShadowMask=shadowMask;
    params.uRayReflectionStrength = hasRayReflections ? quality.reflStrength : 0.0f;
    params.uGIRadiance = useGI ? giRadiance : nullptr;
    // Only an executed cube pass sets a per-light index. Ray visibility covers the sum.
    params.uShadowMaskMode=shadowMask ? (params.shadow.uShadowLightIndex >= 0 ? 1 : 2) : 0;
    params.uPositionCoverage=gbuffer.TextureResource(EHardwareGBufferSemantic::PositionCoverage);
    params.uGeometricNormal=gbuffer.TextureResource(EHardwareGBufferSemantic::GeometricNormal);
    params.uShadingNormal=gbuffer.TextureResource(EHardwareGBufferSemantic::ShadingNormal);
    params.uBaseColorRoughness=gbuffer.TextureResource(EHardwareGBufferSemantic::BaseColorRoughness);
    params.uMaterialProperties=gbuffer.TextureResource(EHardwareGBufferSemantic::MaterialProperties);
    params.uEmissive=gbuffer.TextureResource(EHardwareGBufferSemantic::Emissive);
    params.uDepth=gbuffer.DepthResource();
    if (!params.uPositionCoverage || !params.uGeometricNormal || !params.uShadingNormal || !params.uBaseColorRoughness || !params.uMaterialProperties || !params.uEmissive || !params.uDepth) { commands.EndRenderPass(); if(diagnostic) *diagnostic="Raster lighting missing G-buffer texture"; return false; }
    params.uSky=environmentTexture_.get();
    const auto ibl = ibl_.Textures();
    params.uHasIBL = ibl.prefiltered ? 1 : 0;
    params.uIrradiance = ibl.irradiance;
    params.uPrefilteredEnvironment = ibl.prefiltered;
    params.uBRDFLUT = ibl.brdfLUT;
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
    const auto lights = PackRenderLights(scene);
    params.uPointLightCount = lightCount;
    params.uDirectionalLightCount = lights.count - lights.points;
    params.uPointLightPositions = lights.positions;
    params.uPointLightSources = lights.sources;
    commands.SetParameters(shader.Pipeline(),&params,shader.Layout());
    commands.Draw(3);
    commands.EndRenderPass();
    if (!commands.CheckError("Raster lighting pass",error)) { if (diagnostic) *diagnostic=error; return false; }
    ++stats_.lightingPasses;
    if (diagnostic) diagnostic->clear();
    return true;
}

bool URasterLightingPass::RenderReflections(const UHardwareGBuffer& gbuffer, FRHITexture& target,
                                            const FRayEffectOutputs& effects, FRHIDevice& device,
                                            FRHICommandList& commands, std::string* diagnostic)
{
    if (diagnostic) diagnostic->clear();
    const auto& desc = target.Desc();
    auto* optical = effects.opticalContributionResource;
    std::unique_ptr<FRHITexture> external;
    if (optical) {
        if (optical->Desc().width != desc.width || optical->Desc().height != desc.height)
            return true;
    } else {
        // The legacy GL ray backends expose borrowed texture names.
        const auto& view = effects.opticalContributionTarget;
        if (!view || !view->valid || !view->identity ||
            view->width != desc.width || view->height != desc.height)
            return true;
        FRHITextureDesc opticalDesc;
        opticalDesc.width = desc.width;
        opticalDesc.height = desc.height;
        opticalDesc.format = ERHIPixelFormat::RGBA16F;
        external = device.RegisterExternalTexture(opticalDesc, view->identity);
        if (!external) return true;
        optical = external.get();
    }

    auto* map = device.GlobalShaderMap();
    if (!map) {
        if (diagnostic) *diagnostic = "Reflection shader map unavailable";
        return false;
    }
    TShaderRef<FReflectionShader> shader(*map);
    if (!shader) {
        if (diagnostic) *diagnostic = "Reflection shader unavailable";
        return false;
    }
    FReflectionShader::FParameters params;
    params.uPositionCoverage = gbuffer.TextureResource(EHardwareGBufferSemantic::PositionCoverage);
    params.uEmissive = gbuffer.TextureResource(EHardwareGBufferSemantic::Emissive);
    params.uOpticalContribution = optical;
    FRHIRenderPassDesc pass;
    pass.width = target.Desc().width;
    pass.height = target.Desc().height;
    pass.colors = {{&target, ERHILoadOp::Load, ERHIStoreOp::Store}};
    commands.BeginRenderPass(pass);
    commands.SetPipeline(shader.Pipeline());
    commands.SetParameters(shader.Pipeline(), &params, shader.Layout());
    commands.Draw(3);
    commands.EndRenderPass();
    std::string error;
    if (!commands.CheckError("Reflection pass", error)) {
        if (diagnostic) *diagnostic = error;
        return false;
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
    ForgetCurrentResources();
}

void URasterLightingPass::ForgetCurrentResources() noexcept
{
    initialized_ = false;
    environmentTexture_.reset();
    ibl_.Reset();
    iblFallbackReason_.clear();
    device_ = nullptr;
    contextGeneration_ = 0;
    environmentPath_.clear();
    environmentStamp_ = 0;
    pointLightLimit_ = 0;
    overflowWarnings_.clear();
}
