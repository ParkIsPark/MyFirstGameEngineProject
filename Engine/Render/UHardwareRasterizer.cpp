#include "RenderCommand.h"
#include "UHardwareRasterizer.h"

#include "FRenderScene.h"
#include "FEnvironmentIBL.h"
#include "FRenderQuality.h"
#include "FRenderTarget.h"
#include "FGlobalShaderMap.h"
#include "RHIDeviceFactory.h"
#include "FMeshRenderData.h"
#include "FTransform.h"
#include "FTextureSamplingPolicy.h"
#include "Material.h"
#include "Shaders/HardwareRasterShaders.h"
#include "Shaders/DisplacementShaders.h"
#include <atomic>
#include "Shaders/SharedLightingShaderSource.h"
#include "UGPUMeshCache.h"
#include "UHardwareGBuffer.h"
#include "UMesh.h"
#include "Vertex.h"
#include "ACamera.h"
#include "../RHI/Vulkan/FVulkanDevice.h"

#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <vector>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <tuple>
#include <iostream>

namespace
{
FTextureSamplingPolicy SamplingPolicy(FRHIDevice& device, float requested) {
    FTextureSamplingPolicy policy; policy.requestedAnisotropy=requested;
    device.TextureAnisotropyLimit(policy.anisotropySupported,policy.maximumAnisotropy); return policy;
}
bool ValidMesh(const UMesh& mesh)
{
    return mesh.HasValidGeometry();
}

const FResolvedRenderMaterial& MaterialFor(const FRenderMeshInstance& instance,
                                           std::uint32_t slot,
                                           std::uint32_t& identity)
{
    static const FResolvedRenderMaterial fallback;
    if (instance.materialOverride)
    {
        identity = instance.materialOverrideIdentity;
        return *instance.materialOverride;
    }
    if (instance.materialSlots.empty())
    {
        identity = 0;
        return fallback;
    }
    const std::size_t resolvedSlot = slot < instance.materialSlots.size() ? slot : 0;
    identity = resolvedSlot < instance.materialSlotIdentities.size()
        ? instance.materialSlotIdentities[resolvedSlot] : 0;
    return instance.materialSlots[resolvedSlot];
}

std::size_t CullVariant(const FRenderMeshInstance& instance, const FResolvedRenderMaterial& material)
{
    if (material.twoSided) return 2;
    return glm::determinant(glm::mat3(instance.modelTransform)) < 0.0f ? 1u : 0u;
}
const FRHIVertexLayout& PatchVertexLayout()
{
    static_assert(offsetof(FPatchVertex, vertex) == 0);
    static_assert(offsetof(FPatchVertex, overrideEdge) == offsetof(Vertex, displacementNormal) + sizeof(glm::vec3));
    static_assert(offsetof(Vertex, displacementUV) == offsetof(Vertex, uv) + sizeof(glm::vec2));
    static const FRHIVertexLayout layout{{
        {0,3,ERHIAttributeType::Float,false,offsetof(Vertex,position)},
        {1,3,ERHIAttributeType::Float,false,offsetof(Vertex,normal)},
        {2,4,ERHIAttributeType::Float,false,offsetof(Vertex,uv)},
        {7,4,ERHIAttributeType::Float,false,offsetof(Vertex,displacementNormal)},
        {8,4,ERHIAttributeType::Float,false,offsetof(FPatchVertex,edgeUV)},
        {15,4,ERHIAttributeType::Float,false,offsetof(Vertex,tangent)}
    }, sizeof(FPatchVertex)};
    return layout;
}
void ConfigureTranslucency(FRHIGraphicsPipelineDesc& desc, bool pbr, bool tessellated, std::size_t winding)
{
    desc.shaderName = tessellated ? "TessTranslucency" : "Translucency";
    desc.permutationId = pbr ? 1u : 0u;
    desc.colorFormats = {ERHIPixelFormat::RGBA16F};
    desc.depthTest = true;
    desc.depthWrite = false;
    desc.depthCompare = ERHIDepthCompare::Less;
    desc.blendMode = ERHIBlendMode::PremultipliedAlpha;
    desc.frontFace = winding == 1 ? ERHIFrontFace::CW : ERHIFrontFace::CCW;
    desc.cullMode = winding == 2 ? ERHICullMode::None : ERHICullMode::Back;
}
struct FDrawItem {
    const FRenderMeshInstance* instance;
    FMeshDrawCommand command;
    const FResolvedRenderMaterial* material;
    std::uint32_t materialIdentity;
    std::size_t variant;
    float translucentSortDepth;
};
struct FDrawBatch { std::size_t first, count; };
struct FDrawList {
    std::vector<FDrawItem> items;
    std::vector<FMeshInstanceData> instances;
    std::vector<FDrawBatch> batches;
    bool hasTranslucency = false;
};
FDrawList MakeDrawList(const FRenderScene& scene, EMeshDrawPass pass, bool includeTranslucent, FRHIDevice& device,
                       const glm::mat4* shadowClip = nullptr, std::uint64_t* culled = nullptr,
                       const glm::vec3* lightPosition = nullptr, float radius = 0.f)
{
    FDrawList list;
    const bool vulkan = dynamic_cast<FVulkanDevice*>(&device) != nullptr;
    const bool tessellation = device.SupportsTessellation();
    for (const auto& instance : scene.meshes) {
        if (!instance.mesh || !ValidMesh(*instance.mesh) || (pass != EMeshDrawPass::Shadow && !instance.rasterVisible)) continue;
        const auto fallback = instance.drawCommands.empty() ? FMeshDrawCommandBuilder::Build(instance, 0) : std::vector<FMeshDrawCommand>{};
        const auto& built = instance.drawCommands.empty() ? fallback : instance.drawCommands;
        if (pass == EMeshDrawPass::Shadow && (!instance.castShadow || !IsRenderMeshWithinDistance(scene.camera, instance) ||
            (lightPosition && !IsRenderMeshWithinRadius(instance, *lightPosition, radius)) ||
            (shadowClip && !IsRenderMeshInClipVolume(instance, *shadowClip)))) {
            if (culled) for (const auto& command : built) if (command.pass == pass) ++*culled;
            continue;
        }
        for (const auto& command : built) {
            if (pass == EMeshDrawPass::Base && command.pass == EMeshDrawPass::Translucency)
                list.hasTranslucency = true;
            if (command.pass != pass || (!includeTranslucent && command.translucent)) continue;
            std::uint32_t identity = 0;
            const auto& material = MaterialFor(instance, command.section.materialSlot, identity);
            const glm::vec3 delta = glm::vec3(instance.modelTransform[3]) - scene.camera.eye;
            auto draw = command;
            if (draw.bTessellation && !tessellation) {
                static std::atomic<bool> warnedGL{false}, warnedVK{false};
                if (!(vulkan ? warnedVK : warnedGL).exchange(true))
                    std::cerr << (vulkan ? "[Vulkan] tessellationShader" : "[GL] OpenGL 4.0 tessellation")
                              << " unavailable, drawing base mesh\n";
                draw.bTessellation = false;
            }
            const float sortDepth = scene.camera.orthographic ? glm::dot(delta, -scene.camera.backward) : glm::dot(delta, delta);
            list.items.push_back({&instance, draw, &material, identity, CullVariant(instance, material), sortDepth});
        }
    }
    auto key = [](const FDrawItem& item) {
        const Material* source = item.material->source;
        const bool hasTexture = source && (item.command.bTessellation || (source->texWidth > 0 && source->texHeight > 0 && !source->texData.empty()) || !source->normalPixels.data.empty() || !source->ormPixels.data.empty() || !source->emissivePixels.data.empty());
        return std::make_tuple(item.variant, item.instance->shadingModel, item.command.assetId, item.command.section.firstIndex,
            reinterpret_cast<std::uintptr_t>(hasTexture ? source : nullptr), item.command.bTessellation);
    };
    std::stable_sort(list.items.begin(), list.items.end(), [&](const FDrawItem& a, const FDrawItem& b) {
        if (a.command.translucent != b.command.translucent) return !a.command.translucent;
        if (a.command.translucent) return a.translucentSortDepth > b.translucentSortDepth;
        return key(a) < key(b);
    });
    for (std::size_t i = 0; i < list.items.size(); ++i) {
        const auto& item = list.items[i]; const auto& material = *item.material;
        glm::vec2 tiling = item.instance->uvTiling;
        if (material.source) tiling *= material.source->uvTiling;
        FMeshInstanceData data{};
        data.model = item.instance->modelTransform;
        data.normal = item.instance->normalTransform;
        data.identities = {item.instance->objectIdentity, item.materialIdentity};
        if (pass == EMeshDrawPass::Base || pass == EMeshDrawPass::Translucency || item.command.bTessellation) {
            if (vulkan) {
                data.baseColorRoughness = {material.baseColor, material.roughness};
                data.metallicMicroOcclusionAOOpacity = {material.metallic, material.microOcclusion, material.ao, material.opacity};
                data.emissiveTilingX = {material.emissive, tiling.x};
                data.tilingY = {tiling.y, 0.0f, material.specular, 0.0f};
            } else {
                const auto phong = material.Phong();
                data.baseColorRoughness = {phong.kd, phong.shininess};
                data.metallicMicroOcclusionAOOpacity = {phong.ka, PhongMirrorFactor(phong)};
                data.emissiveTilingX = {phong.ks * phong.microOcclusion, tiling.x};
                data.tilingY = {material.emissive, tiling.y};
            }
        }
        list.instances.push_back(data);
        if (i && !item.command.translucent && !list.items[i - 1].command.translucent && key(item) == key(list.items[i - 1]))
            ++list.batches.back().count;
        else list.batches.push_back({i, 1});
    }
    return list;
}
bool UploadInstances(FRHIDevice& device, std::unique_ptr<FRHIBuffer>& buffer,
                     const FDrawList& list, std::uint64_t& uploads)
{
    if (list.instances.empty()) return true;
    const auto bytes = list.instances.size() * sizeof(FMeshInstanceData);
    if (!buffer) buffer = device.CreateBuffer(ERHIBufferUsage::Instance, list.instances.data(), bytes);
    else if (!device.UpdateBuffer(*buffer, list.instances.data(), bytes)) return false;
    if (!buffer) return false;
    ++uploads;
    return true;
}
std::uint64_t TextureSignature(const Material& material)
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
    mix(&material.texWidth, sizeof(material.texWidth));
    mix(&material.texHeight, sizeof(material.texHeight));
    mix(&material.texChannels, sizeof(material.texChannels));
    const std::uint64_t runtimeRevision = material.RuntimeRevision();
    mix(&runtimeRevision, sizeof(runtimeRevision));
    const std::size_t size = material.texData.size();
    mix(&size, sizeof(size));
    if (!material.diffuseTexPath.empty())
        mix(material.diffuseTexPath.data(), material.diffuseTexPath.size());
    std::error_code stampError;
    const auto stamp = std::filesystem::last_write_time(
        material.diffuseTexPath, stampError);
    const auto stampValue = stampError ? std::filesystem::file_time_type::duration::rep{} :
        stamp.time_since_epoch().count();
    mix(&stampValue, sizeof(stampValue));
    return hash;
}
}

std::uint64_t FRHIMeshUploadAdapter::ActiveContextGeneration() const noexcept
{
    return device_ && device_->IsContextActive() ? device_->ContextGeneration() : 0;
}

FGPUMeshResource FRHIMeshUploadAdapter::CreateAndUpload(
    const FMeshGPUUploadView& upload, std::uint64_t generation)
{
    if (!device_)
        throw std::runtime_error("GPU mesh upload has no active RHI device");
    if (!generation || !device_->IsContextActive() || device_->ContextGeneration()!=generation)
        throw std::invalid_argument("GPU mesh upload context generation does not match the active context");
    if (!upload.vertices || !upload.indices || !upload.vertexCount || !upload.indexCount)
        throw std::runtime_error("GPU mesh upload rejected empty geometry");
    pendingVertices_=device_->CreateBuffer(ERHIBufferUsage::Vertex,upload.vertices,upload.vertexCount*sizeof(Vertex));
    if (!pendingVertices_) throw std::runtime_error("GPU vertex buffer upload failed");
    pendingIndices_=device_->CreateBuffer(ERHIBufferUsage::Index,upload.indices,upload.indexCount*sizeof(std::uint32_t));
    if (!pendingIndices_) { pendingVertices_.reset(); throw std::runtime_error("GPU index buffer upload failed"); }
    FGPUMeshResource resource; resource.contextGeneration=generation;
    resource.uploadIdentity=pendingVertices_->ResourceId();
    resource.indexCount=upload.indexCount;
    return resource;
}
void FRHIMeshUploadAdapter::TransferBuffers(FMeshRenderData& data)
{
    data.vertexBuffer=std::move(pendingVertices_); data.indexBuffer=std::move(pendingIndices_);
    static_assert(std::is_standard_layout<Vertex>::value, "Vertex must support offsetof");
    data.layout.stride=sizeof(Vertex);
    data.layout.attributes={{0,3,ERHIAttributeType::Float,false,offsetof(Vertex,position)},
                            {1,3,ERHIAttributeType::Float,false,offsetof(Vertex,normal)},
                            {2,2,ERHIAttributeType::Float,false,offsetof(Vertex,uv)},{15,4,ERHIAttributeType::Float,false,offsetof(Vertex,tangent)}};
}
bool FRHIMeshUploadAdapter::Reupload(FGPUMeshResource&, const FMeshGPUUploadView&, std::string& diagnostic) noexcept
{
    diagnostic="GPU mesh RHI buffers are required for reupload"; return false;
}
bool FRHIMeshUploadAdapter::ReuploadRenderData(FGPUMeshResource& resource, const FMeshGPUUploadView& upload,
                                                  FMeshRenderData& data, std::string& diagnostic) noexcept
{
    if (!device_) { diagnostic="GPU mesh reupload has no active RHI device"; return false; }
    if (!data.vertexBuffer || !data.indexBuffer || !upload.vertices || !upload.indices ||
        !upload.vertexCount || !upload.indexCount || !device_->IsContextActive() || device_->ContextGeneration()!=resource.contextGeneration) {
        diagnostic="GPU mesh reupload rejected invalid resource or context"; return false;
    }
    if (!device_->UpdateBuffer(*data.vertexBuffer,upload.vertices,upload.vertexCount*sizeof(Vertex)) ||
        !device_->UpdateBuffer(*data.indexBuffer,upload.indices,upload.indexCount*sizeof(std::uint32_t))) {
        diagnostic="GPU mesh buffer reupload failed"; return false;
    }
    data.patchVertices.reset(); data.patchIndices.reset();
    diagnostic.clear(); return true;
}
bool FRHIMeshUploadAdapter::ReuploadVertexRange(FGPUMeshResource& resource, const FMeshGPUUploadView& upload,
        FMeshRenderData& data, std::size_t first, std::size_t count, std::size_t& patchBytes, std::string& diagnostic) noexcept
{
    patchBytes=0;
    if(!device_ || !data.vertexBuffer || !data.indexBuffer || !upload.vertices || !count ||
       first>upload.vertexCount || count>upload.vertexCount-first ||
       upload.indexCount!=data.indexCount || data.vertexBuffer->Size()!=upload.vertexCount*sizeof(Vertex) ||
       !device_->IsContextActive() || device_->ContextGeneration()!=resource.contextGeneration) return false;
    try {
        if(!device_->UpdateBufferRange(*data.vertexBuffer,first*sizeof(Vertex),upload.vertices+first,count*sizeof(Vertex))) return false;
        if(data.patchVertices) {
            // This path is only advertised by unique-position terrain updates;
            // its patch stream contains exactly one FPatchVertex per vertex.
            if(data.patchVertices->Size()!=upload.vertexCount*sizeof(FPatchVertex)) return false;
            std::vector<FPatchVertex> patches; patches.reserve(count);
            for(size_t i=first;i<first+count;++i) patches.push_back({upload.vertices[i]});
            if(!device_->UpdateBufferRange(*data.patchVertices,first*sizeof(FPatchVertex),patches.data(),patches.size()*sizeof(FPatchVertex))) return false;
            patchBytes=patches.size()*sizeof(FPatchVertex);
        }
        diagnostic.clear(); return true;
    } catch (...) { diagnostic="GPU mesh range upload failed"; return false; }
}
void FRHIMeshUploadAdapter::Destroy(FGPUMeshResource& resource) noexcept
{
    resource={};
}
void FRHIMeshUploadAdapter::Abandon(FGPUMeshResource& resource) noexcept { resource={}; }

UHardwareRasterizer::~UHardwareRasterizer() noexcept
{
    Shutdown();
}

void UHardwareRasterizer::UploadMaterial(const FResolvedRenderMaterial& material,
                                        FRHITexture* texture,
                                        FBaseShader::FParameters& params) const
{
    bool repeat=true;
    if (material.source) repeat=material.source->wrapMode==EWrapMode::Repeat;
    params.uRepeatDiffuseTexture=repeat ? 1 : 0; params.uHasDiffuseTexture=texture ? 1 : 0;
    params.uDiffuseTexture=texture;
}

bool UHardwareRasterizer::Init(std::uint64_t generation, std::string* diagnostic)
{
    if (generation == 0) {
        if (diagnostic) *diagnostic = "Hardware raster initialization context generation does not match the active context";
        return false;
    }
    std::string scratch;
    if (!ownedDevice_ || ownedDevice_->ContextGeneration() != generation) {
        auto candidate=CreateRHIDevice(ERHIBackend::OpenGL,generation,diagnostic ? *diagnostic : scratch);
        if (!candidate) return false;
        if (ownedDevice_) Shutdown();
        ownedDevice_=std::move(candidate);
    }
    return Init(*ownedDevice_, generation, diagnostic);
}

bool UHardwareRasterizer::Init(FRHIDevice& device, std::uint64_t generation, std::string* diagnostic)
{
    if (!generation || device.ContextGeneration() != generation || !device.IsContextActive()) {
        if (diagnostic) *diagnostic = "Hardware raster initialization context generation does not match the active context";
        return false;
    }
    if (opaquePipeline_ && contextGeneration_ == generation && device_ == &device) return true;
    if (opaquePipeline_) {
        ClearMaterialTextures();
        depthInstances_.reset(); baseInstances_.reset(); shadowInstances_.reset(); alphaInstances_.reset();
        depthPipeline_=opaquePipeline_=nullptr;
    }
    patches_ = {}; alphaPipelines_ = {};
    device_ = &device; contextGeneration_ = generation;
    int components=0, textureUnits=0; device.GeometryLimits(components,textureUnits);
    if (textureUnits < 2 || components < 160) {
        if (diagnostic) *diagnostic = "Hardware raster Gouraud/Flat lighting exceeds geometry-stage GL3.3 limits";
        contextGeneration_=0; device_=nullptr; return false;
    }
    pointLightLimit_ = std::min(ShaderPointLightCapacity, std::max(1, (components-64)/6));
    std::string error;
    auto* map=device.GlobalShaderMap();
    if (!map || !map->Init(device,error)) { if (diagnostic) *diagnostic=error.empty() ? "Global shader map unavailable" : error; contextGeneration_=0; device_=nullptr; return false; }
    TShaderRef<FDepthShader> depth(*map); TShaderRef<FBaseShader> base(*map);
    if (!depth || !base) { if (diagnostic) *diagnostic="Raster shaders unavailable"; contextGeneration_=0; device_=nullptr; return false; }
    TShaderRef<FForwardShader> forward(*map);
    if (!forward) { if (diagnostic) *diagnostic="Forward shader unavailable"; contextGeneration_=0; device_=nullptr; return false; }
    const auto variants=[&](FRHIGraphicsPipelineDesc desc, std::array<FRHIGraphicsPipeline*,3>& result) {
        desc.cullMode=ERHICullMode::Back; desc.frontFace=ERHIFrontFace::CCW;
        result[0]=device.GetOrCreatePipeline(desc,error);
        desc.frontFace=ERHIFrontFace::CW; result[1]=device.GetOrCreatePipeline(desc,error);
        desc.cullMode=ERHICullMode::None; desc.frontFace=ERHIFrontFace::CCW;
        result[2]=device.GetOrCreatePipeline(desc,error);
        return result[0] && result[1] && result[2];
    };
    auto depthDesc=FDepthShader::Description(); auto forwardDepth=depthDesc; forwardDepth.colorFormats.clear();
    auto baseDesc=FBaseShader::Description(); auto translucent=baseDesc; translucent.depthWrite=true; translucent.depthCompare=ERHIDepthCompare::Less;
    auto forwardDesc=FForwardShader::Description(); auto forwardTranslucent=forwardDesc; forwardTranslucent.depthWrite=true; forwardTranslucent.depthCompare=ERHIDepthCompare::Less;
    if (!variants(depthDesc,depthVariants_) || !variants(forwardDepth,forwardDepthVariants_) ||
        !variants(FPointShadowShader::Description(),shadowVariants_) ||
        !variants(baseDesc,opaqueVariants_) || !variants(translucent,translucentVariants_) ||
        !variants(forwardDesc,forwardOpaqueVariants_) || !variants(forwardTranslucent,forwardTranslucentVariants_)) {
        if (diagnostic) *diagnostic=error; contextGeneration_=0; device_=nullptr; return false;
    }
    depthPipeline_=depthVariants_[0]; forwardDepthPipeline_=forwardDepthVariants_[0];
    opaquePipeline_=opaqueVariants_[0]; translucentPipeline_=translucentVariants_[0];
    forwardOpaquePipeline_=forwardOpaqueVariants_[0]; forwardTranslucentPipeline_=forwardTranslucentVariants_[0];
    if (diagnostic) diagnostic->clear(); return true;
}

void UHardwareRasterizer::Shutdown() noexcept
{
    if (IsRenderingThreadRunning() && !IsInRenderingThread()) {
        EnqueueRenderCommand("ReleaseRasterizer", [this] { Shutdown(); });
        FlushRenderingCommands();
        return;
    }
    ClearMaterialTextures();
    depthInstances_.reset(); baseInstances_.reset(); shadowInstances_.reset(); alphaInstances_.reset();
    depthPipeline_=forwardDepthPipeline_=opaquePipeline_=translucentPipeline_=forwardOpaquePipeline_=forwardTranslucentPipeline_=nullptr;
    patches_ = {}; alphaPipelines_ = {};
    depthVariants_={}; forwardDepthVariants_={}; shadowVariants_={}; opaqueVariants_={}; translucentVariants_={}; forwardOpaqueVariants_={}; forwardTranslucentVariants_={};
    contextGeneration_=0; pointLightLimit_=0; device_=nullptr; ownedDevice_.reset();
}

void UHardwareRasterizer::BindPatch(const FRenderCamera& camera, EPatchPass pass, std::size_t winding, const FResolvedRenderMaterial& material,
                                    const FRHIRenderPassDesc& target, const glm::mat4& projection,
                                    FRHICommandList& commands, const FForwardShader::FParameters* base,
                                    const glm::mat4* receiver, glm::ivec2 receiverSize)
{
    struct FParameters {
        FForwardShader::FParameters draw;
        glm::mat4 levelProjection;
        glm::vec4 viewport, displacement, levelEye;
        FRHITexture* height = nullptr;
    } params;
    auto& cached = patches_[static_cast<std::size_t>(pass)][winding];
    std::string error;
    if (!cached.pipeline) {
        const bool forward = pass == EPatchPass::Forward || pass == EPatchPass::ForwardTranslucent;
        const bool depth = pass == EPatchPass::Depth || pass == EPatchPass::DepthOnly;
        auto desc = depth ? FDepthShader::Description() : forward ? FForwardShader::Description() : FBaseShader::Description();
        if (pass == EPatchPass::DepthOnly) desc.colorFormats.clear();
        if (pass == EPatchPass::Translucent || pass == EPatchPass::ForwardTranslucent) {
            desc.depthWrite = true;
            desc.depthCompare = ERHIDepthCompare::Less;
        }
        desc.shaderName = depth ? "TessDepth" : forward ? "TessForward" : "TessRaster";
        desc.frontFace = winding == 1 ? ERHIFrontFace::CW : ERHIFrontFace::CCW;
        desc.cullMode = winding == 2 ? ERHICullMode::None : ERHICullMode::Back;
        const bool alpha = pass == EPatchPass::AlphaPhong || pass == EPatchPass::AlphaPbr;
        if (alpha) ConfigureTranslucency(desc, pass == EPatchPass::AlphaPbr, true, winding);
        desc.patchControlPoints = 3;
        desc.vertexLayout = PatchVertexLayout();
        desc.instanceLayout = MeshInstanceLayout(true);
        desc.tessControlSource = DisplacementShaders::Control;
        desc.tessEvaluationSource = DisplacementShaders::Evaluation;
        // Use one vertex program in every patch pass, including forward and shadow depth.
        auto gl400 = [](const char* source) {
            std::string code = source ? source : "";
            if (!code.empty()) code.replace(0, code.find('\n'), "#version 400 core\n#define TESSELLATED 1");
            return code;
        };
        const auto vertex = gl400(HardwareRasterShaders::Vertex);
        const auto geometry = gl400(desc.geometrySource);
        const auto fragment = gl400(desc.fragmentSource);
        desc.vertexSource = vertex.c_str();
        if (desc.geometrySource) desc.geometrySource = geometry.c_str();
        if (desc.fragmentSource) desc.fragmentSource = fragment.c_str();
        auto* pipeline = device_->GetOrCreatePipeline(desc, error);
        if (!pipeline) throw std::runtime_error(error);
        auto fields = forward ? FForwardShader::Fields() : FBaseShader::Fields();
        if (depth) fields = FDepthShader::Fields();
        if (alpha) fields = FForwardShader::TranslucencyFields(pass == EPatchPass::AlphaPbr);
        static_assert(offsetof(FParameters, draw) == 0 && offsetof(FForwardShader::FParameters, base) == 0 &&
                      offsetof(FBaseShader::FParameters, uViewProjection) == offsetof(FDepthShader::FParameters, uViewProjection));
        fields.push_back({"uLevelProjection", offsetof(FParameters, levelProjection), EShaderParameterType::Mat4});
        fields.push_back({"uLevelEye", offsetof(FParameters, levelEye), EShaderParameterType::Vec4});
        fields.push_back({"uPatchViewport", offsetof(FParameters, viewport), EShaderParameterType::Vec4});
        fields.push_back({"uDisplacement", offsetof(FParameters, displacement), EShaderParameterType::Vec4});
        fields.push_back({"uDisplacementTexture", offsetof(FParameters, height), EShaderParameterType::Texture});
        if (!device_->BuildShaderParameterLayout(*pipeline, fields, cached.layout, error)) throw std::runtime_error(error);
        cached.pipeline = pipeline;
    }

    if (base) params.draw = *base;
    params.draw.base.uViewProjection = projection;
    const auto* source = material.source;
    if (source && !ResolveAdditionalTexture(source->displacementPixels, source->RuntimeRevision(), false, 1.0f,
                                            params.height, *device_, commands, error)) throw std::runtime_error(error);
    // Pipeline winding includes the cube viewport inversion. The TCS works in clip space.
    const bool vulkan = dynamic_cast<FVulkanDevice*>(device_) != nullptr;
    float sign = winding == 2 ? 0.0f : winding == 1 ? -1.0f : 1.0f;
    if (vulkan && target.depth.texture->Desc().cube) sign = -sign;
    params.levelProjection = receiver ? *receiver : projection;
    params.levelEye = glm::vec4(camera.eye, std::max(camera.nearDistance, 0.0001f));
    if (!receiver) receiverSize = glm::ivec2(target.width, target.height);
    params.viewport = {float(receiverSize.x), float(receiverSize.y), sign, vulkan ? 0.0f : 1.0f};
    params.displacement = {params.height ? material.displacementMagnitude : 0.0f, material.displacementCenter,
                           source && source->wrapMode == EWrapMode::Repeat ? 1.0f : 0.0f, params.height ? 1.0f : 0.0f};
    commands.SetPipeline(*cached.pipeline);
    commands.SetCullMode(winding == 2 ? ERHICullMode::None : ERHICullMode::Back);
    commands.SetParameters(*cached.pipeline, &params, cached.layout);
}

bool UHardwareRasterizer::ResolveMaterialTexture(
    const Material* material, std::uint64_t contextGeneration, float requestedAnisotropy,
    FRHITexture*& texture, FRHIDevice& device, FRHICommandList& commands, std::string& diagnostic)
{
    texture=nullptr; if (!material) return true;
    const int channels=material->texChannels>0 ? material->texChannels : 3;
    const std::size_t required=material->texWidth>0 && material->texHeight>0 ? static_cast<std::size_t>(material->texWidth)*material->texHeight*channels : 0;
    if (!required || material->texData.size()<required || channels>4) return true;
    auto signatureIt=materialSignaturesThisFrame_.find(material);
    if(signatureIt==materialSignaturesThisFrame_.end()) { signatureIt=materialSignaturesThisFrame_.emplace(material,TextureSignature(*material)).first; ++materialTextureHashComputations_; }
    const auto signature=signatureIt->second;
    auto it=materialTextures_.find(material);
    if(it!=materialTextures_.end()) {
        it->second.lastUsedFrame=materialTextureFrame_;
        texture=it->second.texture.get();
        if(texture && it->second.signature==signature) {
            const auto sampling=SamplingPolicy(device,requestedAnisotropy);
            const float effective=sampling.EffectiveAnisotropy();
            if(sampling.anisotropySupported && it->second.effectiveAnisotropy!=effective) {
                if (!device.UpdateTextureAnisotropy(*texture,effective) || !commands.CheckError("Material texture anisotropy update",diagnostic)) return false;
                it->second.effectiveAnisotropy=effective;
            }
            return true;
        }
    }
    if(!device.DrainErrors()) { diagnostic="Material texture upload could not drain the pre-existing error queue"; ++materialTextureUploadFailures_; return false; }
    const auto sampling=SamplingPolicy(device,requestedAnisotropy);
    const auto canonical=ResampleRGBA8ToLayer(*material,material->texWidth,material->texHeight);
    FRHITextureDesc desc; desc.width=material->texWidth; desc.height=material->texHeight; desc.format=ERHIPixelFormat::SRGBA8;
    desc.initialData=canonical.data(); desc.generateMipmaps=true; desc.minFilter=ERHITextureFilter::LinearMipmapLinear;
    desc.magFilter=ERHITextureFilter::Linear; desc.anisotropy=sampling.EffectiveAnisotropy();
    auto candidate=device.CreateTexture(desc); if(candidate) ++resourceAllocations_;
    const bool injected=failNextMaterialTextureUploadForTesting_; failNextMaterialTextureUploadForTesting_=false;
    if(injected || !candidate || !commands.CheckError("Material texture upload",diagnostic)) {
        if(candidate) { candidate.reset(); ++releasedResources_; }
        if(injected) diagnostic="Injected material texture upload failure";
        ++materialTextureUploadFailures_; return false;
    }
    if(it!=materialTextures_.end() && it->second.texture) ++releasedResources_;
    FMaterialTextureResource committed; committed.texture=std::move(candidate); committed.signature=signature;
    committed.lastUsedFrame=materialTextureFrame_; committed.effectiveAnisotropy=desc.anisotropy;
    materialTextures_[material]=std::move(committed); texture=materialTextures_[material].texture.get();
    ++materialTextureUploads_; diagnostic.clear(); return true;
}

bool UHardwareRasterizer::ResolveAdditionalTexture(const FMaterialTexturePixels& pixels,
    std::uint64_t revision, bool srgb, float anisotropy, FRHITexture*& texture,
    FRHIDevice& device, FRHICommandList& commands, std::string& diagnostic)
{
    texture = nullptr;
    if (pixels.width <= 0 || pixels.height <= 0 || pixels.channels < 1 || pixels.channels > 4 ||
        pixels.data.size() < static_cast<std::size_t>(pixels.width) * pixels.height * pixels.channels) return true;
    auto it = additionalTextures_.find(&pixels);
    if (it != additionalTextures_.end() && it->second.texture && it->second.signature == revision) {
        it->second.lastUsedFrame = materialTextureFrame_;
        texture = it->second.texture.get();
        const auto sampling = SamplingPolicy(device, anisotropy);
        const float effective = sampling.EffectiveAnisotropy();
        if (sampling.anisotropySupported && effective != it->second.effectiveAnisotropy) {
            if (!device.UpdateTextureAnisotropy(*texture, effective) || !commands.CheckError("Material map anisotropy update", diagnostic)) return false;
            it->second.effectiveAnisotropy = effective;
        }
        return true;
    }
    Material canonicalSource;
    canonicalSource.texData = pixels.data; canonicalSource.texWidth = pixels.width;
    canonicalSource.texHeight = pixels.height; canonicalSource.texChannels = pixels.channels;
    const auto rgba = ResampleRGBA8ToLayer(canonicalSource, pixels.width, pixels.height);
    FRHITextureDesc desc; desc.width = pixels.width; desc.height = pixels.height;
    desc.format = srgb ? ERHIPixelFormat::SRGBA8 : ERHIPixelFormat::RGBA8;
    desc.initialData = rgba.data(); desc.generateMipmaps = true;
    desc.minFilter = ERHITextureFilter::LinearMipmapLinear; desc.magFilter = ERHITextureFilter::Linear;
    desc.anisotropy = SamplingPolicy(device, anisotropy).EffectiveAnisotropy();
    auto candidate = device.CreateTexture(desc);
    if (candidate) ++resourceAllocations_;
    if (!candidate || !commands.CheckError("Material map upload", diagnostic)) {
        if (candidate) ++releasedResources_;
        ++materialTextureUploadFailures_; return false;
    }
    if (it != additionalTextures_.end() && it->second.texture) ++releasedResources_;
    FMaterialTextureResource resource; resource.texture = std::move(candidate);
    resource.signature = revision; resource.lastUsedFrame = materialTextureFrame_; resource.effectiveAnisotropy = desc.anisotropy;
    additionalTextures_[&pixels] = std::move(resource);
    texture = additionalTextures_[&pixels].texture.get(); ++materialTextureUploads_; return true;
}

void UHardwareRasterizer::ReleaseUnusedAdditionalTextures() noexcept
{
    for (auto it=additionalTextures_.begin(); it!=additionalTextures_.end();) {
        if (it->second.lastUsedFrame == materialTextureFrame_) { ++it; continue; }
        if (it->second.texture && device_ && device_->IsContextActive()) ++releasedResources_;
        it = additionalTextures_.erase(it);
    }
}
void UHardwareRasterizer::ReleaseUnusedMaterialTextures() noexcept
{
    for(auto it=materialTextures_.begin();it!=materialTextures_.end();) {
        if(it->second.lastUsedFrame==materialTextureFrame_) { ++it; continue; }
        if(it->second.texture && device_ && device_->IsContextActive()) ++releasedResources_;
        it=materialTextures_.erase(it);
    }
}
void UHardwareRasterizer::ClearMaterialTextures() noexcept
{
    if(contextGeneration_ && device_ && device_->IsContextActive()) {
        for(auto& p:materialTextures_) if(p.second.texture) ++releasedResources_;
        for(auto& p:additionalTextures_) if(p.second.texture) ++releasedResources_;
    }
    materialTextures_.clear(); additionalTextures_.clear(); materialSignaturesThisFrame_.clear();
}

std::uint64_t UHardwareRasterizer::ResourceIdentity() const
{
    std::uint64_t value = (1469598103934665603ull ^ contextGeneration_) * 1099511628211ull;
    value = (value ^ (baseInstances_ ? baseInstances_->ResourceId() : 0)) * 1099511628211ull;
    value = (value ^ (depthInstances_ ? depthInstances_->ResourceId() : 0)) * 1099511628211ull;
    for (const auto& entry : materialTextures_)
    {
        value = (value ^ (entry.second.texture ? entry.second.texture->ResourceId() : 0)) * 1099511628211ull;
        value = (value ^ entry.second.signature) * 1099511628211ull;
    }
    for (const auto& entry : additionalTextures_) {
        value = (value ^ (entry.second.texture ? entry.second.texture->ResourceId() : 0)) * 1099511628211ull;
        value = (value ^ entry.second.signature) * 1099511628211ull;
    }
    return value;
}

namespace
{
void BindMesh(FRHIDevice& device, FRHICommandList& commands, const UMesh& mesh, FRHIBuffer& instances,
              std::size_t first, bool patches)
{
    static const auto triangles = MeshInstanceLayout();
    static const auto patchInstances = MeshInstanceLayout(true);
    auto& data = *mesh.RenderData();
    if (patches && !data.patchVertices) {
        std::vector<FPatchVertex> points;
        std::vector<uint32_t> elements;
        mesh.BuildPatchGeometry(points, elements);
        auto vb = device.CreateBuffer(ERHIBufferUsage::Vertex, points.data(), points.size() * sizeof(FPatchVertex));
        auto ib = device.CreateBuffer(ERHIBufferUsage::Index, elements.data(), elements.size() * sizeof(uint32_t));
        if (!vb || !ib) throw std::runtime_error("Patch mesh upload failed");
        data.patchVertices = std::move(vb);
        data.patchIndices = std::move(ib);
    }
    if (patches) commands.SetVertexInput(*data.patchVertices, PatchVertexLayout(), data.patchIndices.get());
    else commands.SetVertexInput(*data.vertexBuffer, data.layout, data.indexBuffer.get());
    commands.SetInstanceInput(instances, patches ? patchInstances : triangles,
                              static_cast<std::uint32_t>(first * sizeof(FMeshInstanceData)));
}
FRHIRenderPassDesc GeometryPass(UHardwareGBuffer& gbuffer, bool clear)
{
    FRHIRenderPassDesc pass; pass.width=gbuffer.Width(); pass.height=gbuffer.Height();
    const float values[8][4]={{0,0,0,0},{0,0,1,0},{0,0,1,0},{1,1,1,0},{0,0,0,0},{0,0,0,0},{0,0,0,0},{0,0,0,0}};
    for(unsigned i=0;i<8;++i) {
        FRHIColorAttachment color; color.texture=gbuffer.TextureResource(static_cast<EHardwareGBufferSemantic>(i));
        color.load=clear ? ERHILoadOp::Clear : ERHILoadOp::Load;
        for(unsigned j=0;j<4;++j) color.clear[j]=values[i][j]; pass.colors.push_back(color);
    }
    pass.depth.texture=gbuffer.DepthResource(); pass.depth.load=clear ? ERHILoadOp::Clear : ERHILoadOp::Load;
    return pass;
}
struct FEndPass { FRHICommandList& commands; ~FEndPass() { commands.EndRenderPass(); } };
struct FScopedOwnedDevice
{
    UGPUMeshCache& cache;
    FRHIDevice* previous;
    FScopedOwnedDevice(UGPUMeshCache& target, FRHIDevice& device)
        : cache(target), previous(target.GetDevice()) { cache.SetDevice(&device); }
    ~FScopedOwnedDevice() { cache.SetDevice(previous); }
};
}

bool UHardwareRasterizer::RenderGeometry(const FRenderScene& scene, UGPUMeshCache& meshCache,
                                         UHardwareGBuffer& gbuffer, std::uint64_t generation, std::string* diagnostic)
{
    return RenderGeometry(scene,FRenderQuality{},meshCache,gbuffer,generation,diagnostic);
}
bool UHardwareRasterizer::RenderGeometry(const FRenderScene& scene, const FRenderQuality& quality,
                                         UGPUMeshCache& meshCache, UHardwareGBuffer& gbuffer,
                                         std::uint64_t generation, std::string* diagnostic)
{
    if (!Init(generation,diagnostic)) return false;
    FScopedOwnedDevice scopedDevice(meshCache, *device_);
    auto commands=device_->CreateCommandList();
    if (!commands) { if(diagnostic) *diagnostic="Cannot create RHI command list"; return false; }
    return RenderDepthPrePass(scene,meshCache,gbuffer,generation,*device_,*commands,diagnostic)
        && RenderBasePass(scene,quality,meshCache,gbuffer,generation,*device_,*commands,diagnostic);
}
bool UHardwareRasterizer::RenderDepthPrePass(const FRenderScene& scene, UGPUMeshCache& cache,
                                              UHardwareGBuffer& gbuffer, std::uint64_t generation, std::string* diagnostic)
{
    if (!Init(generation,diagnostic)) return false;
    FScopedOwnedDevice scopedDevice(cache, *device_);
    auto commands=device_->CreateCommandList();
    if (!commands) { if(diagnostic) *diagnostic="Cannot create RHI command list"; return false; }
    return RenderDepthPrePass(scene,cache,gbuffer,generation,*device_,*commands,diagnostic);
}
bool UHardwareRasterizer::RenderBasePass(const FRenderScene& scene, const FRenderQuality& quality,
                                         UGPUMeshCache& cache, UHardwareGBuffer& gbuffer,
                                         std::uint64_t generation, std::string* diagnostic)
{
    if (!Init(generation,diagnostic)) return false;
    FScopedOwnedDevice scopedDevice(cache, *device_);
    auto commands=device_->CreateCommandList();
    if (!commands) { if(diagnostic) *diagnostic="Cannot create RHI command list"; return false; }
    return RenderBasePass(scene,quality,cache,gbuffer,generation,*device_,*commands,diagnostic);
}
bool UHardwareRasterizer::RenderDepthPrePass(const FRenderScene& scene, UGPUMeshCache& cache,
                                              UHardwareGBuffer& gbuffer, std::uint64_t generation,
                                              FRHIDevice& device, FRHICommandList& commands, std::string* diagnostic)
{
    if (!gbuffer.IsComplete() || gbuffer.ContextGeneration()!=generation) { if(diagnostic) *diagnostic="Hardware depth G-buffer or context is invalid"; return false; }
    return RenderDepthToPass(scene,cache,GeometryPass(gbuffer,true),generation,device,commands,false,diagnostic);
}
bool UHardwareRasterizer::RenderDepthPrePass(const FRenderScene& scene, UGPUMeshCache& cache, FRHITexture& depth,
                                              std::uint64_t generation, FRHIDevice& device, FRHICommandList& commands, bool includeTranslucent, std::string* diagnostic)
{
    FRHIRenderPassDesc pass; pass.width=depth.Desc().width; pass.height=depth.Desc().height;
    pass.depth.texture=&depth; pass.depth.load=ERHILoadOp::Clear;
    return RenderDepthToPass(scene,cache,pass,generation,device,commands,includeTranslucent,diagnostic);
}
bool UHardwareRasterizer::RenderDepthToPass(const FRenderScene& scene, UGPUMeshCache& cache, const FRHIRenderPassDesc& pass,
                                            std::uint64_t generation, FRHIDevice& device, FRHICommandList& commands, bool includeTranslucent, std::string* diagnostic)
{
    if ((!opaquePipeline_ || contextGeneration_!=generation || device_!=&device) && !Init(device,generation,diagnostic)) return false;
    if (!generation || generation!=device.ContextGeneration() || !device.IsContextActive()) { if(diagnostic) *diagnostic="Hardware depth context is invalid"; return false; }
    cache.SetDevice(&device);
    commands.BeginRenderPass(pass); FEndPass end{commands};
    if (pass.colors.empty()) commands.SetPipeline(*forwardDepthPipeline_);
    else commands.SetPipeline(*depthPipeline_);
    FDepthShader::FParameters params; params.uViewProjection = BuildViewProjection(scene.camera, device.ClipSpaceCorrection());
    TShaderRef<FDepthShader> shader(*device.GlobalShaderMap());
    try {
        const auto list = MakeDrawList(scene, EMeshDrawPass::Depth, includeTranslucent, device);
        if (!UploadInstances(device, depthInstances_, list, instanceBufferUploads_)) throw std::runtime_error("Depth instance upload failed");
        for (const auto& batch : list.batches) {
            const auto& item = list.items[batch.first];
            const auto& resource = cache.Acquire(*item.instance->mesh, generation);
            if (!resource.indexCount || !item.instance->mesh->RenderData() || !item.instance->mesh->RenderData()->vertexBuffer || !item.instance->mesh->RenderData()->indexBuffer) continue;
            BindMesh(device, commands, *item.instance->mesh, *depthInstances_, batch.first, item.command.bTessellation);
            if (item.command.bTessellation) {
                BindPatch(scene.camera, pass.colors.empty() ? EPatchPass::DepthOnly : EPatchPass::Depth,
                          item.variant, *item.material, pass, params.uViewProjection, commands);
            } else {
                auto& variants = pass.colors.empty() ? forwardDepthVariants_ : depthVariants_;
                auto& pipeline = *variants[item.variant];
                commands.SetPipeline(pipeline); commands.SetCullMode(item.variant == 2 ? ERHICullMode::None : ERHICullMode::Back); commands.SetParameters(pipeline, &params, shader.Layout());
            }
            commands.DrawIndexedInstanced(item.command.section.indexCount, item.command.section.firstIndex, static_cast<std::uint32_t>(batch.count));
        }
    } catch(const std::exception& error) { if(diagnostic) *diagnostic=std::string("Hardware depth geometry failed: ")+error.what(); return false; }
    if(diagnostic) diagnostic->clear(); return true;
}
bool UHardwareRasterizer::RenderBasePass(const FRenderScene& scene, const FRenderQuality& quality,
                                         UGPUMeshCache& cache, UHardwareGBuffer& gbuffer, std::uint64_t generation,
                                         FRHIDevice& device, FRHICommandList& commands, std::string* diagnostic)
{
    if (!gbuffer.IsComplete() || gbuffer.ContextGeneration()!=generation) { if(diagnostic) *diagnostic="Hardware raster G-buffer or context is invalid"; return false; }
    return RenderBaseToPass(scene,quality,cache,GeometryPass(gbuffer,false),nullptr,false,generation,device,commands,diagnostic);
}
bool UHardwareRasterizer::RenderForwardBasePass(const FRenderScene& scene, const FRenderQuality& quality, UGPUMeshCache& cache,
                                                FRHITexture& color, FRHITexture& depth, FRHITexture* sky, std::uint64_t generation,
                                                FRHIDevice& device, FRHICommandList& commands, std::string* diagnostic, const FShadowParameters* shadow)
{
    FRHIRenderPassDesc pass; pass.width=color.Desc().width; pass.height=color.Desc().height;
    FRHIColorAttachment attachment; attachment.texture=&color; attachment.load=ERHILoadOp::Load; pass.colors.push_back(attachment);
    pass.depth.texture=&depth; pass.depth.load=ERHILoadOp::Load;
    return RenderBaseToPass(scene,quality,cache,pass,sky,true,generation,device,commands,diagnostic,shadow);
}
bool UHardwareRasterizer::HasTranslucency(const FRenderScene& scene)
{
    for (const auto& instance : scene.meshes) {
        if (!instance.mesh || !instance.rasterVisible) continue;
        if (instance.materialOverride) {
            if (instance.materialOverride->IsAlphaBlended()) return true;
            continue;
        }
        for (const auto& section : instance.mesh->Sections()) {
            std::uint32_t identity;
            if (MaterialFor(instance, section.materialSlot, identity).IsAlphaBlended()) return true;
        }
    }
    return false;
}

bool UHardwareRasterizer::RenderTranslucency(const FRenderScene& scene, const FRenderQuality& quality,
    UGPUMeshCache& cache, FRHITexture& color, FRHITexture& depth, FRHITexture* sky,
    const FEnvironmentIBLTextures& ibl, const FShadowParameters& shadow, std::uint64_t generation,
    FRHIDevice& device, FRHICommandList& commands, std::string* diagnostic)
{
    FRHIRenderPassDesc pass;
    pass.width = color.Desc().width; pass.height = color.Desc().height;
    pass.colors = {{&color, ERHILoadOp::Load}};
    pass.depth.texture = &depth; pass.depth.load = ERHILoadOp::Load;
    return RenderBaseToPass(scene, quality, cache, pass, sky, true, generation, device, commands,
                            diagnostic, &shadow, &ibl);
}
bool UHardwareRasterizer::RenderBaseToPass(const FRenderScene& scene, const FRenderQuality& quality, UGPUMeshCache& cache,
                                           const FRHIRenderPassDesc& pass, FRHITexture* sky, bool forward, std::uint64_t generation,
                                           FRHIDevice& device, FRHICommandList& commands, std::string* diagnostic, const FShadowParameters* shadow,
                                           const FEnvironmentIBLTextures* translucency)
{
    if ((!opaquePipeline_ || contextGeneration_!=generation || device_!=&device) && !Init(device,generation,diagnostic)) return false;
    if (!generation || generation!=device.ContextGeneration() || !device.IsContextActive()) { if(diagnostic) *diagnostic="Hardware raster context is invalid"; return false; }
    cache.SetDevice(&device);
    commands.BeginRenderPass(pass); FEndPass end{commands};
    const bool pbr = scene.shadingModel == ERenderShadingModel::Pbr;
    if (!translucency) {
        if (forward) commands.SetPipeline(*forwardOpaquePipeline_);
        else commands.SetPipeline(*opaquePipeline_);
        // Share one texture epoch across BasePass, shadow maps and translucency.
        ReleaseUnusedAdditionalTextures();
        ++materialTextureFrame_; materialSignaturesThisFrame_.clear();
        if(materialTextureFrame_==0) { ClearMaterialTextures(); materialTextureFrame_=1; }
    }
    FForwardShader::FParameters forwardParams; auto& params=forwardParams.base; forwardParams.uEye=scene.camera.eye; forwardParams.uCameraBackward=scene.camera.backward; forwardParams.uOrthographic=scene.camera.orthographic;
    if (shadow) forwardParams.shadow=*shadow;
    if (translucency) {
        forwardParams.uHasIBL = translucency->prefiltered ? 1 : 0;
        forwardParams.uIrradiance = translucency->irradiance;
        forwardParams.uPrefilteredEnvironment = translucency->prefiltered;
        forwardParams.uBRDFLUT = translucency->brdfLUT;
    }
    forwardParams.uSky=sky; forwardParams.uHasSky=sky ? 1 : 0;
    forwardParams.uEnvironmentTint=scene.environment.tint; forwardParams.uSkyHorizon=scene.environment.horizon;
    forwardParams.uSkyZenith=scene.environment.zenith; forwardParams.uSkyExponent=scene.environment.exponent;
    forwardParams.uAmbientStrength=quality.ambientStrength;
    PackRenderLights(scene).SetRasterLights(forwardParams, pointLightLimit_);
    params.uViewProjection = BuildViewProjection(scene.camera, device.ClipSpaceCorrection());
    TShaderRef<FBaseShader> shader(*device.GlobalShaderMap());
    TShaderRef<FForwardShader> forwardShader(*device.GlobalShaderMap());
    try {
        auto& instances = translucency ? alphaInstances_ : baseInstances_;
        const auto list = MakeDrawList(scene, translucency ? EMeshDrawPass::Translucency : EMeshDrawPass::Base, true, device);
        if (!UploadInstances(device, instances, list, instanceBufferUploads_)) throw std::runtime_error("Base instance upload failed");
        for (const auto& batch : list.batches) {
            const auto& item = list.items[batch.first];
            const auto& instance = *item.instance; const auto& material = *item.material;
            forwardParams.uShadingModel = static_cast<int>(instance.shadingModel);
            const auto& resource = cache.Acquire(*instance.mesh, generation);
            if (!resource.indexCount || !instance.mesh->RenderData() || !instance.mesh->RenderData()->vertexBuffer || !instance.mesh->RenderData()->indexBuffer) continue;
            BindMesh(device, commands, *instance.mesh, *instances, batch.first, item.command.bTessellation);
            FRHITexture* texture = nullptr; std::string error;
            if (!ResolveMaterialTexture(material.source, generation, quality.anisotropy, texture, device, commands, error)) {
                ReleaseUnusedMaterialTextures(); if (diagnostic) *diagnostic = error; return false;
            }
            UploadMaterial(material, texture, params);
            params.uNormalTexture = params.uORMTexture = params.uEmissiveTexture = nullptr;
            if (material.source && dynamic_cast<FVulkanDevice*>(&device)) {
                const auto& source = *material.source;
                if (!ResolveAdditionalTexture(source.normalPixels, source.RuntimeRevision(), false, quality.anisotropy, params.uNormalTexture, device, commands, error) ||
                    !ResolveAdditionalTexture(source.ormPixels, source.RuntimeRevision(), false, quality.anisotropy, params.uORMTexture, device, commands, error) ||
                    !ResolveAdditionalTexture(source.emissivePixels, source.RuntimeRevision(), true, quality.anisotropy, params.uEmissiveTexture, device, commands, error)) {
                    if (diagnostic) *diagnostic = error; return false;
                }
            }
            params.uHasNormalTexture = params.uNormalTexture ? 1 : 0;
            params.uHasORMTexture = params.uORMTexture ? 1 : 0;
            params.uHasEmissiveTexture = params.uEmissiveTexture ? 1 : 0;
            if (item.command.bTessellation) {
                const auto patchPass = translucency ? (pbr ? EPatchPass::AlphaPbr : EPatchPass::AlphaPhong) : forward
                    ? (item.command.translucent ? EPatchPass::ForwardTranslucent : EPatchPass::Forward)
                    : (item.command.translucent ? EPatchPass::Translucent : EPatchPass::Base);
                BindPatch(scene.camera, patchPass, item.variant, material, pass, params.uViewProjection, commands, &forwardParams);
            } else if (translucency) {
                auto& cached = alphaPipelines_[pbr][item.variant];
                if (!cached.pipeline) {
                    auto desc = FBaseShader::Description();
                    ConfigureTranslucency(desc, pbr, false, item.variant);
                    auto* pipeline = device.GetOrCreatePipeline(desc, error);
                    if (!pipeline || !device.BuildShaderParameterLayout(*pipeline,
                            FForwardShader::TranslucencyFields(pbr), cached.layout, error))
                        throw std::runtime_error(error);
                    cached.pipeline = pipeline;
                }
                commands.SetPipeline(*cached.pipeline);
                commands.SetCullMode(item.variant == 2 ? ERHICullMode::None : ERHICullMode::Back);
                commands.SetParameters(*cached.pipeline, &forwardParams, cached.layout);
            } else {
                const bool opaque = !item.command.translucent;
                auto& variants = forward ? (opaque ? forwardOpaqueVariants_ : forwardTranslucentVariants_) : (opaque ? opaqueVariants_ : translucentVariants_);
                FRHIGraphicsPipeline& pipeline = *variants[item.variant]; commands.SetPipeline(pipeline); commands.SetCullMode(item.variant == 2 ? ERHICullMode::None : ERHICullMode::Back);
                if (forward) commands.SetParameters(pipeline, &forwardParams, forwardShader.Layout());
                else commands.SetParameters(pipeline, &params, shader.Layout());
            }
            commands.DrawIndexedInstanced(item.command.section.indexCount, item.command.section.firstIndex, static_cast<std::uint32_t>(batch.count));
            ++indexedDrawCalls_; instancesDrawn_ += batch.count;
        }
        // Retire after the last material draw so alpha-only textures survive the next BasePass.
        if (!list.hasTranslucency || !dynamic_cast<FVulkanDevice*>(&device))
            ReleaseUnusedMaterialTextures();
    } catch(const std::exception& error) { if(diagnostic) *diagnostic=std::string("Hardware raster geometry failed: ")+error.what(); return false; }
    std::string error;
    if(!commands.CheckError("Hardware raster geometry",error)) { if(diagnostic) *diagnostic=error; return false; }
    if(diagnostic) diagnostic->clear(); return true;
}

bool UHardwareRasterizer::RenderPointShadow(const FRenderScene& scene, UGPUMeshCache& cache, FRHITexture& cube,
                                            const glm::vec3& light, float nearPlane, float farPlane, glm::ivec2 receiverSize,
                                            std::uint64_t generation, FRHIDevice& device,
                                            FRHICommandList& commands, std::string* diagnostic, float radius)
{
    if (!cube.Desc().cube || nearPlane<=0.0f || farPlane<=nearPlane) return false;
    glm::mat4 projection(0.0f);
    projection[0][0]=1.0f; projection[1][1]=1.0f;
    projection[2][2]=-(farPlane+nearPlane)/(farPlane-nearPlane);
    projection[2][3]=-1.0f; projection[3][2]=-2.0f*farPlane*nearPlane/(farPlane-nearPlane);
    const bool vulkan=dynamic_cast<FVulkanDevice*>(&device)!=nullptr;
    if (vulkan) {
        glm::mat4 depthCorrection(1.0f); depthCorrection[2][2]=0.5f; depthCorrection[3][2]=0.5f;
        projection=depthCorrection*projection;
    }
    const glm::vec3 directions[6]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    const glm::vec3 up[6]={{0,-1,0},{0,-1,0},{0,0,1},{0,0,-1},{0,-1,0},{0,-1,0}};
    glm::mat4 matrices[6];
    for (unsigned face=0;face<6;++face)
        matrices[face]=projection*glm::lookAt(light,light+directions[face],up[face]);
    return RenderShadowDepth(scene,cache,cube,matrices,receiverSize,generation,device,commands,diagnostic,&light,radius);
}

bool UHardwareRasterizer::RenderShadowDepth(const FRenderScene& scene, UGPUMeshCache& cache,
                                            FRHITexture& target, const glm::mat4* matrices, glm::ivec2 receiverSize,
                                            std::uint64_t generation, FRHIDevice& device,
                                            FRHICommandList& commands, std::string* diagnostic,
                                            const glm::vec3* lightPosition, float radius)
{
    const bool vulkan=dynamic_cast<FVulkanDevice*>(&device)!=nullptr;
    auto* map=device.GlobalShaderMap();
    if (!map) return false;
    TShaderRef<FPointShadowShader> shader(*map);
    if (!shader) return false;
    if (device_!=&device || contextGeneration_!=generation || !shadowVariants_[0] || !shadowVariants_[1] || !shadowVariants_[2]) {
        if (diagnostic) *diagnostic="Shadow pipelines unavailable for context";
        return false;
    }
    cache.SetDevice(&device);
    try {
        const auto receiver = BuildViewProjection(scene.camera, device.ClipSpaceCorrection());
        const unsigned faceCount = target.Desc().cube ? 6u : 1u;
        std::vector<FDrawList> lists;
        FDrawList upload;
        for (unsigned face = 0; face < faceCount; ++face) {
            std::uint64_t culled = 0;
            auto list = MakeDrawList(scene, EMeshDrawPass::Shadow, true, device, &matrices[face], &culled, lightPosition, radius);
            shadowCulledDraws_ += culled;
            if (target.Desc().cube) pointShadowCulledDrawsByFace_[face] += culled;
            else sunShadowCulledDraws_ += culled;
            const auto offset = upload.instances.size();
            for (auto& batch : list.batches) batch.first += offset;
            upload.instances.insert(upload.instances.end(), list.instances.begin(), list.instances.end());
            lists.push_back(std::move(list));
        }
        if (!UploadInstances(device, shadowInstances_, upload, instanceBufferUploads_)) throw std::runtime_error("Shadow instance upload failed");
        for (unsigned face=0;face<faceCount;++face) {
            const auto& list = lists[face];
            const auto offset = list.batches.empty() ? 0 : list.batches.front().first;
            FRHIRenderPassDesc pass; pass.width=target.Desc().width; pass.height=target.Desc().height;
            pass.depth.texture=&target; pass.depth.cubeFace=face; pass.depth.load=ERHILoadOp::Clear;
            commands.BeginRenderPass(pass); FEndPass end{commands};
            FPointShadowShader::FParameters params; params.uShadowMatrix=matrices[face];
            for (const auto& batch : list.batches) {
                const auto& item = list.items[batch.first - offset];
                const auto& resource = cache.Acquire(*item.instance->mesh, generation);
                if (!resource.indexCount || !item.instance->mesh->RenderData() || !item.instance->mesh->RenderData()->vertexBuffer || !item.instance->mesh->RenderData()->indexBuffer) continue;
                BindMesh(device, commands, *item.instance->mesh, *shadowInstances_, batch.first, item.command.bTessellation);
                // Only Vulkan cube faces use a positive-height viewport.
                const auto variant = vulkan && target.Desc().cube && item.variant != 2 ? 1u - item.variant : item.variant;
                if (item.command.bTessellation) {
                    BindPatch(scene.camera, EPatchPass::DepthOnly, variant, *item.material, pass, params.uShadowMatrix, commands, nullptr, &receiver, receiverSize);
                } else {
                    auto& pipeline = *shadowVariants_[variant];
                    commands.SetPipeline(pipeline); commands.SetCullMode(item.variant == 2 ? ERHICullMode::None : ERHICullMode::Back); commands.SetParameters(pipeline, &params, shader.Layout());
                }
                commands.DrawIndexedInstanced(item.command.section.indexCount, item.command.section.firstIndex, static_cast<std::uint32_t>(batch.count));
                ++shadowDrawCalls_;
            }
        }
    } catch(const std::exception& e) { if(diagnostic) *diagnostic=e.what(); return false; }
    std::string error; if (!commands.CheckError("Shadow depth",error)) { if(diagnostic) *diagnostic=error; return false; }
    if(diagnostic) diagnostic->clear(); return true;
}

bool UHardwareRasterizer::RenderForwardBackground(const FRenderScene& scene, const FRenderQuality&, FRHITexture& color,
                                                   FRHITexture& depth, FRHITexture* sky, bool depthView,
                                                   FRHIDevice& device, FRHICommandList& commands, std::string* diagnostic)
{
    auto* map=device.GlobalShaderMap(); if (!map) { if(diagnostic) *diagnostic="Forward shader map unavailable"; return false; }
    TShaderRef<FForwardBackgroundShader> shader(*map); if(!shader) { if(diagnostic) *diagnostic="Forward background shader unavailable"; return false; }
    FRHIRenderPassDesc pass; pass.width=color.Desc().width; pass.height=color.Desc().height;
    FRHIColorAttachment attachment; attachment.texture=&color; attachment.load=ERHILoadOp::DontCare; pass.colors.push_back(attachment);
    commands.BeginRenderPass(pass); FEndPass end{commands}; commands.SetPipeline(shader.Pipeline());
    FForwardBackgroundShader::FParameters p;
    p.uSky=sky; p.uDepth=&depth; p.uHasSky=sky ? 1 : 0; p.uDepthView=depthView ? 1 : 0;
    p.uCameraRight=scene.camera.right; p.uCameraUp=scene.camera.up; p.uCameraBackward=scene.camera.backward;
    p.uFrustum=glm::vec4(scene.camera.left,scene.camera.rightPlane,scene.camera.bottom,scene.camera.top);
    p.uNearDistance=scene.camera.orthographic ? -1.f : std::max(scene.camera.nearDistance,0.0001f); p.uSkyHorizon=scene.environment.horizon;
    p.uSkyZenith=scene.environment.zenith; p.uSkyExponent=scene.environment.exponent;
    commands.SetParameters(shader.Pipeline(),&p,shader.Layout()); commands.Draw(3);
    std::string error; if(!commands.CheckError("Forward background",error)) { if(diagnostic) *diagnostic=error; return false; }
    return true;
}

bool UHardwareRasterizer::RenderEditorGrid(const FRenderScene& scene, FRHIDevice& device,
                                           const FCompiledGlobalShader& shader, FRHICommandList& commands,
                                           std::string* diagnostic)
{
    const auto& camera = scene.camera;
    FEditorGridShader::FParameters params;
    params.uViewProjection = BuildViewProjection(camera, device.ClipSpaceCorrection());
    params.uEye = camera.eye;
    params.uCameraRight = camera.right;
    params.uCameraUp = camera.up;
    params.uCameraBackward = camera.backward;
    params.uFrustum = {camera.left, camera.rightPlane, camera.bottom, camera.top};
    params.uNearDistance = camera.orthographic ? -1.f : (camera.nearDistance > 0.0f ? camera.nearDistance : 0.1f);
    commands.SetPipeline(*shader.pipeline);
    commands.SetParameters(*shader.pipeline, &params, shader.layout);
    commands.Draw(3);

    std::string error;
    if (commands.CheckError("Editor grid", error)) return true;
    if (diagnostic) *diagnostic = error;
    return false;
}
