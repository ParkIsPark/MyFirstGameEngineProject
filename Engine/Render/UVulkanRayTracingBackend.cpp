#include "UVulkanRayTracingBackend.h"
#include "FRHIDevice.h"
#include "FRHICommandList.h"
#include "FRenderScene.h"
#include "FRenderHistory.h"
#include "Shaders/FGlobalShaderMap.h"
#include "UHardwareGBuffer.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <type_traits>

namespace {
constexpr unsigned Shadow = 1, GI = 2, Optical = 4;
template<class T> void Release(std::unique_ptr<T>& p, FRayTracingBackendStats& s, bool active)
{
    if (!p) return;
    if (active) ++s.releasedResources; else ++s.abandonedResources;
    p.reset();
}
}

UVulkanRayTracingBackend::UVulkanRayTracingBackend(FRHIDevice& device) : device_(device) {}
UVulkanRayTracingBackend::~UVulkanRayTracingBackend() noexcept { Shutdown(); }

bool UVulkanRayTracingBackend::Init(std::uint64_t generation, std::string* diagnostic)
{
    if (generation_ && generation_ != generation) ReleaseResources(false);
    if (!generation || generation != device_.ContextGeneration() || !device_.IsContextActive()) {
        if (diagnostic) *diagnostic = "Vulkan ray backend requires the active device generation";
        return false;
    }
    if (generation_ == generation) return true;
    auto* map = device_.GlobalShaderMap();
    RegisterLazyComputeShader("RayEffects");
    // The scheduler latches Init failures for the entire backend. Cache each
    // result at first RT use and report failures only for the selected mode.
    if (!map) { if (diagnostic) *diagnostic = "Vulkan ray shader map is unavailable"; return false; }
    for (unsigned id = 0; id < shaders_.size(); ++id) {
        shaders_[id] = map->FindCompute("RayEffects", id, shaderErrors_[id]);
    }
    generation_ = generation;
    return true;
}

bool UVulkanRayTracingBackend::ResizeOutputs(int width, int height, unsigned mask, std::string* diagnostic)
{
    if (width_ == width && height_ == height && mask_ == mask) return true;
    int colors = 0, draws = 0, maxSize = 0;
    device_.RenderTargetLimits(colors, draws, maxSize);
    if (width <= 0 || height <= 0 || width > maxSize || height > maxSize) {
        if (diagnostic) *diagnostic = "Vulkan ray output exceeds texture limits";
        return false;
    }
    ++stats_.outputAllocationAttempts;
    std::array<std::unique_ptr<FRHITexture>, 3> candidate;
    FRHITextureDesc desc;
    desc.width = width; desc.height = height; desc.format = ERHIPixelFormat::RGBA16F;
    desc.storage = true;
    for (unsigned i = 0; i < 3; ++i) if (mask & (1u << i)) {
        ++stats_.textureUploadCalls;
        candidate[i] = device_.CreateTexture(desc);
        if (!candidate[i]) {
            for (auto& p : candidate) Release(p, stats_, true);
            if (diagnostic) *diagnostic = "Vulkan ray output creation failed";
            return false;
        }
        ++stats_.resourceAllocations;
    }
    for (auto& p : outputs_) Release(p, stats_, true);
    outputs_ = std::move(candidate);
    width_ = width; height_ = height; mask_ = mask;
    ++stats_.outputAllocations;
    stats_.ownedOutputTextures = !!outputs_[0] + !!outputs_[1] + !!outputs_[2];
    return true;
}

bool UVulkanRayTracingBackend::UploadScene(const FPackedRayScene& packed, float anisotropy, std::string* diagnostic)
{
    if (packed.maximumBLASDepth > 60 || packed.tlasDepth > 28) {
        if (diagnostic) *diagnostic = "Ray scene BVH exceeds bounded traversal stacks";
        return false;
    }
    const bool blas = packed.blasRevision != blasRevision_;
    const bool instances = packed.instanceRevision != instanceRevision_;
    const bool materials = packed.materialRevision != materialRevision_;
    if (!materials && atlas_ && anisotropy_ != anisotropy) {
        if (!device_.UpdateTextureAnisotropy(*atlas_, anisotropy)) {
            if (diagnostic) *diagnostic = "Vulkan ray atlas anisotropy update failed";
            return false;
        }
        anisotropy_ = anisotropy;
    }
    if (!blas && !instances && !materials) return true;
    ++stats_.sceneUploadAttempts;
    std::array<std::unique_ptr<FRHIBuffer>, 8> candidate;
    std::unique_ptr<FRHITexture> atlas;
    auto upload = [&](unsigned index, const auto& data) {
        using Value = typename std::decay_t<decltype(data)>::value_type;
        const Value zero{};
        ++stats_.bufferUploadCalls;
        if (index < 3) stats_.blasUploadBytes += std::max<std::size_t>(1,data.size())*sizeof(Value);
        candidate[index] = device_.CreateBuffer(ERHIBufferUsage::Storage,
            data.empty() ? &zero : data.data(), std::max<std::size_t>(1, data.size()) * sizeof(Value));
        if (candidate[index]) ++stats_.resourceAllocations;
        return candidate[index] != nullptr;
    };
    bool okay = true;
    if (blas) {
        ++stats_.blasUploadAttempts;
        const auto start = std::chrono::steady_clock::now();
        okay = upload(0, packed.triangleTexels) && upload(1, packed.blasNodeTexels) && upload(2, packed.blasTriangleIndices);
        stats_.blasUploadMicroseconds += std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now()-start).count();
    }
    if (okay && instances) {
        ++stats_.instanceUploadAttempts;
        okay = upload(3, packed.instanceTexels) && upload(4, packed.tlasNodeTexels) &&
            upload(5, packed.tlasInstanceIndices) && upload(6, packed.instanceIdentityTexels);
    }
    if (okay && materials) {
        ++stats_.materialUploadAttempts;
        auto values = packed.materialTexels;
        values.insert(values.end(), packed.primaryOpticsTexels.begin(), packed.primaryOpticsTexels.end());
        okay = upload(7, values);
        if (okay) {
            const unsigned char white[4] = {255, 255, 255, 255};
            FRHITextureDesc d;
            d.width = std::max(1, packed.textureWidth); d.height = std::max(1, packed.textureHeight);
            d.arrayLayers = static_cast<std::uint32_t>(std::max(1, packed.textureLayerCount));
            d.format = ERHIPixelFormat::SRGBA8; d.generateMipmaps = true;
            d.minFilter = ERHITextureFilter::LinearMipmapLinear; d.magFilter = ERHITextureFilter::Linear;
            d.anisotropy = anisotropy;
            d.initialData = packed.textureArrayRGBA.empty() ? white : packed.textureArrayRGBA.data();
            ++stats_.textureUploadCalls;
            atlas = device_.CreateTexture(d);
            if (atlas) ++stats_.resourceAllocations;
            okay = atlas != nullptr;
        }
    }
    if (!okay) {
        for (auto& p : candidate) Release(p, stats_, true);
        Release(atlas, stats_, true);
        if (diagnostic) *diagnostic = "Vulkan ray scene upload failed";
        return false;
    }
    auto commit = [&](unsigned first, unsigned end) {
        for (unsigned i = first; i < end; ++i) {
            Release(buffers_[i], stats_, true);
            buffers_[i] = std::move(candidate[i]);
        }
    };
    if (blas) { commit(0, 3); blasRevision_ = packed.blasRevision; ++stats_.blasUploads; }
    if (instances) { commit(3, 7); instanceRevision_ = packed.instanceRevision; ++stats_.instanceUploads; }
    if (materials) {
        commit(7, 8); Release(atlas_, stats_, true); atlas_ = std::move(atlas);
        materialRevision_ = packed.materialRevision; anisotropy_ = anisotropy; ++stats_.materialUploads;
    }
    ++stats_.sceneUploads;
    stats_.CommitCache(sceneCache_.Stats());
    return true;
}

bool UVulkanRayTracingBackend::RenderEffects(const FRayEffectInputs& in,
                                             FRayEffectOutputs& out,
                                             std::string* diagnostic)
{
    out = {};
    const unsigned mask = (in.features.rayTracedShadows ? Shadow : 0u) |
        (in.features.rayTracedGI && in.quality.giSamples > 0 ? GI : 0u) |
        ((in.features.rayTracedReflections && in.quality.reflStrength > 0.0f) ||
          in.features.rayTracedTranslucency ? Optical : 0u);
    if (!in.features.rayTracing || !mask) return true;
    if (!in.gbuffer || !in.scene ||
        !in.gbuffer->IsComplete() || in.gbuffer->ContextGeneration() != in.contextGeneration) {
        if (diagnostic) *diagnostic = "Vulkan ray effects rejected invalid immutable inputs";
        return false;
    }
    if (!Init(in.contextGeneration, diagnostic)) return false;
    const unsigned id = in.scene->shadingModel == ERenderShadingModel::Pbr ? 1u : 0u;
    auto* shader = shaders_[id];
    if (!shader) {
        if (diagnostic) *diagnostic = std::string(id ? "RayEffects PBR (p1): " : "RayEffects Phong (p0): ") +
                                      shaderErrors_[id];
        return false;
    }
    bool bruteForce = false;
    bool bake = device_.SupportsTessellation();
#ifdef ENGINE_TEST_HOOKS
    bruteForce = bruteForceForTest;
    bake &= !skipBakeForTest;
#endif
    const auto& packed = sceneCache_.Prepare(*in.scene, bake, bruteForce);
    stats_.ObserveWork(sceneCache_.Stats());
    warnings_ = packed.warnings;
    if (!packed.valid) { if (diagnostic) *diagnostic = packed.diagnostic; return false; }
    if (!ResizeOutputs(in.width, in.height, mask, diagnostic) ||
        !UploadScene(packed, in.quality.anisotropy, diagnostic)) return false;
    auto commands = device_.CreateCommandList();
    if (!commands || !commands->SetComputeShader(*shader)) {
        if (diagnostic) *diagnostic = "Vulkan ray compute command list unavailable";
        return false;
    }
    const char* bufferNames[] = {"Triangles", "BLASNodes", "BLASIndices", "Instances",
        "TLASNodes", "TLASIndices", "InstanceIdentities", "Materials"};
    for (unsigned i = 0; i < buffers_.size(); ++i)
        if (!buffers_[i] || !commands->SetStorageBuffer(bufferNames[i], *buffers_[i])) {
            if (diagnostic) *diagnostic = commands->ComputeDiagnostic();
            return false;
        }
    const char* imageNames[] = {"oShadowMask", "oGIRadiance", "oOpticalContribution"};
    for (unsigned i = 0; i < outputs_.size(); ++i)
        if (outputs_[i] && !commands->SetStorageImage(imageNames[i], *outputs_[i])) {
            if (diagnostic) *diagnostic = commands->ComputeDiagnostic();
            return false;
        }
    auto texture = [&](const char* name, FRHITexture* resource) {
        const int unit = shader->TextureUnit(name);
        if (resource && unit >= 0) commands->SetTexture(static_cast<unsigned>(unit), *resource);
    };
    texture("uPositionCoverage", in.gbuffer->TextureResource(EHardwareGBufferSemantic::PositionCoverage));
    texture("uGeometricNormal", in.gbuffer->TextureResource(EHardwareGBufferSemantic::GeometricNormal));
    texture("uShadingNormal", in.gbuffer->TextureResource(EHardwareGBufferSemantic::ShadingNormal));
    texture("uBaseColorRoughness", in.gbuffer->TextureResource(EHardwareGBufferSemantic::BaseColorRoughness));
    texture("uMaterialProperties", in.gbuffer->TextureResource(EHardwareGBufferSemantic::MaterialProperties));
    texture("uIdentity", in.gbuffer->TextureResource(EHardwareGBufferSemantic::Identity));
    const auto& prev = in.previous;
    // Bind valid descriptors even on a reset, without allocating dummy images.
    texture("uPrevGI", prev.filteredGI ? prev.filteredGI : in.gbuffer->TextureResource(EHardwareGBufferSemantic::PositionCoverage));
    texture("uPrevDepth", prev.depth ? prev.depth : in.gbuffer->DepthTexture());
    texture("uPrevNormal", prev.normal ? prev.normal : in.gbuffer->TextureResource(EHardwareGBufferSemantic::ShadingNormal));
    texture("uPrevIdentity", prev.identity ? prev.identity : in.gbuffer->TextureResource(EHardwareGBufferSemantic::Identity));
    texture("uSky", in.environmentResource);
    texture("uIrradiance", in.ibl.irradiance);
    texture("uPrefilteredEnvironment", in.ibl.prefiltered);
    texture("uBRDFLUT", in.ibl.brdfLUT);
    texture("uMaterialAtlas", atlas_.get());
    auto set = [&](const char* name, const auto& value) { commands->SetUniform(shader->UniformLocation(name), value); };
    set("uOutputSize", glm::ivec2(in.width, in.height));
    set("uPrevViewProj", prev.viewProj);
    bool hasPrevGI = prev.filteredGI != nullptr;
#ifdef ENGINE_TEST_HOOKS
    hasPrevGI &= !disableFeedbackForTest;
#endif
    set("uHasPrevGI", int(hasPrevGI));
    set("uDoShadows", int(bool(mask & Shadow))); set("uDoGI", int(bool(mask & GI)));
    set("uDoReflections", int(in.features.rayTracedReflections && in.quality.reflStrength > 0));
    set("uDoTranslucency", int(in.features.rayTracedTranslucency));
    set("uPrimaryOpticsBase", static_cast<int>(packed.materialTexels.size()));
    set("uPrimaryMaterialCount", static_cast<int>(packed.primaryOpticsTexels.size() / 2));
    set("uHasSky", int(in.environmentResource != nullptr));
    set("uHasIBL", int(in.ibl.prefiltered != nullptr));
    set("uInstanceCount", packed.instanceCount);
    set("uEye", in.scene->camera.eye); set("uEnvironmentTint", in.scene->environment.tint);
    set("uSkyHorizon", in.scene->environment.horizon); set("uSkyZenith", in.scene->environment.zenith);
    set("uSkyExponent", in.scene->environment.exponent);
    set("uAmbientStrength", in.quality.ambientStrength);
    set("uOpticsFrameIndex", int(in.opticsFrameIndex & 0x7fffffffu));
    set("uGISamples", std::clamp(in.quality.giSamples, 0, 32));
    set("uGIBounces", std::clamp(in.quality.giBounces, 0, 4));
    set("uFrameIndex", TemporalShaderFrameIndex({in.historySignature, in.frameIndex, false, 1}));
    set("uGIStrength", in.quality.giStrength); set("uReflectionStrength", in.quality.reflStrength);
    set("uShadowSamples", std::clamp(in.quality.shadowSamples, 1, 16));
    set("uShadowSoftness", std::max(in.quality.shadowSoftness, 0.0f));
    const auto lights = PackRenderLights(*in.scene);
    set("uLightCount", lights.count);
    set("uPointLightCount", lights.points);
    // Secondary hits can need sun visibility even with raster primary shadows.
    set("uSunShadowIndex", (in.features.shadows || in.features.rayTracedShadows) ? lights.shadowSun : -1);
    commands->SetUniformArray(shader->UniformLocation("uLightRadii"), lights.radii.data(), lights.Capacity);
    commands->SetUniformArray(shader->UniformLocation("uLightPositions"), lights.positions.data(), lights.Capacity);
    commands->SetUniformArray(shader->UniformLocation("uLightSources"), lights.sources.data(), lights.Capacity);
    if (!commands->Dispatch((static_cast<unsigned>(in.width) + 7) / 8,
                            (static_cast<unsigned>(in.height) + 7) / 8, 1)) {
        if (diagnostic) *diagnostic = commands->ComputeDiagnostic();
        return false;
    }
    ++stats_.rayDispatches;
    for (auto& image : outputs_) if (image)
        commands->Transition(*image, ERHIAccess::ShaderWrite, ERHIAccess::ShaderRead);
    ++stats_.memoryBarriers;
    std::string error;
    if (!commands->CheckError("Vulkan ray dispatch", error)) {
        if (diagnostic) *diagnostic = error;
        return false;
    }
    ++stats_.renderCalls;
    auto view = [&](unsigned i) { return FRenderOutputView{outputs_[i]->ResourceId(), width_, height_, true}; };
    if (outputs_[0]) { out.shadowMaskResource = outputs_[0].get(); out.shadowMaskTarget = view(0); }
    if (outputs_[1]) { out.globalIlluminationResource = outputs_[1].get(); out.globalIlluminationTarget = view(1); }
    if (outputs_[2]) { out.opticalContributionResource = outputs_[2].get(); out.opticalContributionTarget = view(2); }
    const auto& materials = in.scene->materialsByIdentity;
    out.accumulateOptics = outputs_[2] && in.features.rayTracedTranslucency && in.quality.temporalFrames > 1 &&
        std::any_of(materials.begin(), materials.end(), [](const FResolvedRenderMaterial& m) {
            return m.IsGlass() && m.opacity < 1.f && m.roughness > .045f;
        });
    if (diagnostic) diagnostic->clear();
    return true;
}

void UVulkanRayTracingBackend::ReleaseResources(bool active) noexcept
{
    for (auto& p : buffers_) Release(p, stats_, active);
    for (auto& p : outputs_) Release(p, stats_, active);
    Release(atlas_, stats_, active);
    shaders_ = {};
    shaderErrors_ = {};
    width_ = height_ = 0; mask_ = 0;
    blasRevision_ = instanceRevision_ = materialRevision_ = 0;
    stats_.ownedOutputTextures = 0; stats_.residentBLAS = 0;
    sceneCache_.Clear();
    stats_.CommitCache(sceneCache_.Stats()); warnings_.clear(); generation_ = 0;
}

void UVulkanRayTracingBackend::Shutdown() noexcept
{
    ReleaseResources(generation_ && generation_ == device_.ContextGeneration() && device_.IsContextActive());
}
