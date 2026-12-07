#include "UHardwareRasterizer.h"

#include "FRenderScene.h"
#include "FRenderQuality.h"
#include "FRenderTarget.h"
#include "FOpenGLDevice.h"
#include "FGlobalShaderMap.h"
#include "FOpenGLCommandList.h"
#include "FMeshRenderData.h"
#include "FTransform.h"
#include "FTextureSamplingPolicy.h"
#include "Material.h"
#include "Shaders/HardwareRasterShaders.h"
#include "Shaders/SharedLightingShaderSource.h"
#include "UGPUMeshCache.h"
#include "UHardwareGBuffer.h"
#include "UMesh.h"
#include "Vertex.h"
#include "ACamera.h"

#include <GL/glew.h>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <vector>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace
{
bool ValidMesh(const UMesh& mesh)
{
    if (mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size() % 3 != 0)
        return false;
    for (std::uint32_t index : mesh.indices)
        if (index >= mesh.vertices.size()) return false;
    return mesh.indices.size() <= static_cast<std::size_t>(std::numeric_limits<int>::max());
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

std::vector<const FRenderMeshInstance*> FrontToBack(const FRenderScene& scene)
{
    std::vector<const FRenderMeshInstance*> result;
    result.reserve(scene.meshes.size());
    for (const auto& instance : scene.meshes) result.push_back(&instance);
    std::stable_sort(result.begin(), result.end(), [&](const auto* a, const auto* b) {
        const glm::vec3 da = glm::vec3(a->modelTransform[3]) - scene.camera.eye;
        const glm::vec3 db = glm::vec3(b->modelTransform[3]) - scene.camera.eye;
        return glm::dot(da, da) < glm::dot(db, db);
    });
    return result;
}
void SceneMatrices(const FRenderScene& scene, glm::mat4& view, glm::mat4& projection)
{
    ACamera camera;
    camera.eye = scene.camera.eye; camera.u = scene.camera.right; camera.v = scene.camera.up;
    camera.w = scene.camera.backward; camera.l = scene.camera.left; camera.r = scene.camera.rightPlane;
    camera.b = scene.camera.bottom; camera.t = scene.camera.top;
    camera.d = scene.camera.nearDistance > 0.0f ? scene.camera.nearDistance : 0.1f;
    view = FTransform::MakeView(camera);
    projection = FTransform::MakeProjFCG(camera.l, camera.r, camera.b, camera.t, -camera.d, -1000.0f);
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

std::uint64_t FOpenGLMeshUploadAdapter::ActiveContextGeneration() const noexcept
{
    return ActiveRenderTargetContextGeneration();
}

FGPUMeshResource FOpenGLMeshUploadAdapter::CreateAndUpload(
    const FMeshGPUUploadView& upload, std::uint64_t generation)
{
    if (!device_)
        throw std::runtime_error("GPU mesh upload has no active RHI device");
    if (!generation || generation != ActiveRenderTargetContextGeneration() || device_->ContextGeneration()!=generation)
        throw std::invalid_argument("GPU mesh upload context generation does not match the active context");
    if (!upload.vertices || !upload.indices || !upload.vertexCount || !upload.indexCount)
        throw std::runtime_error("GPU mesh upload rejected empty geometry");
    pendingVertices_=device_->CreateBuffer(ERHIBufferUsage::Vertex,upload.vertices,upload.vertexCount*sizeof(Vertex));
    if (!pendingVertices_) throw std::runtime_error("GPU vertex buffer upload failed");
    pendingIndices_=device_->CreateBuffer(ERHIBufferUsage::Index,upload.indices,upload.indexCount*sizeof(std::uint32_t));
    if (!pendingIndices_) { pendingVertices_.reset(); throw std::runtime_error("GPU index buffer upload failed"); }
    FGPUMeshResource resource; resource.contextGeneration=generation;
    resource.vertexBuffer=pendingVertices_->NativeHandle(); resource.indexBuffer=pendingIndices_->NativeHandle();
    resource.indexCount=upload.indexCount;
    // Preserve the existing native VAO lifecycle contract until Task 4's callers
    // no longer require it; vertex/index data are allocated solely through RHI.
    GLint previousVAO=0; glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&previousVAO);
    glGenVertexArrays(1,&resource.vao); glBindVertexArray(resource.vao);
    glBindVertexArray(static_cast<unsigned>(previousVAO));
    if (!resource.vao) { pendingVertices_.reset(); pendingIndices_.reset(); throw std::runtime_error("GPU mesh VAO allocation failed"); }
    return resource;
}
void FOpenGLMeshUploadAdapter::TransferBuffers(FMeshRenderData& data)
{
    data.vertexBuffer=std::move(pendingVertices_); data.indexBuffer=std::move(pendingIndices_);
    static_assert(std::is_standard_layout<Vertex>::value, "Vertex must support offsetof");
    data.layout.stride=sizeof(Vertex);
    data.layout.attributes={{0,3,ERHIAttributeType::Float,false,offsetof(Vertex,position)},
                            {1,3,ERHIAttributeType::Float,false,offsetof(Vertex,normal)},
                            {2,2,ERHIAttributeType::Float,false,offsetof(Vertex,uv)}};
}
bool FOpenGLMeshUploadAdapter::Reupload(FGPUMeshResource&, const FMeshGPUUploadView&, std::string& diagnostic) noexcept
{
    diagnostic="GPU mesh RHI buffers are required for reupload"; return false;
}
bool FOpenGLMeshUploadAdapter::ReuploadRenderData(FGPUMeshResource& resource, const FMeshGPUUploadView& upload,
                                                  FMeshRenderData& data, std::string& diagnostic) noexcept
{
    if (!device_) { diagnostic="GPU mesh reupload has no active RHI device"; return false; }
    if (!resource.vao || !data.vertexBuffer || !data.indexBuffer || !upload.vertices || !upload.indices ||
        !upload.vertexCount || !upload.indexCount || resource.contextGeneration!=ActiveRenderTargetContextGeneration() ||
        device_->ContextGeneration()!=resource.contextGeneration) {
        diagnostic="GPU mesh reupload rejected invalid resource or context"; return false;
    }
    if (!device_->UpdateBuffer(*data.vertexBuffer,upload.vertices,upload.vertexCount*sizeof(Vertex)) ||
        !device_->UpdateBuffer(*data.indexBuffer,upload.indices,upload.indexCount*sizeof(std::uint32_t))) {
        diagnostic="GPU mesh buffer reupload failed"; return false;
    }
    diagnostic.clear(); return true;
}
void FOpenGLMeshUploadAdapter::Destroy(FGPUMeshResource& resource) noexcept
{
    if (resource.contextGeneration && resource.contextGeneration==ActiveRenderTargetContextGeneration() && resource.vao)
        glDeleteVertexArrays(1,&resource.vao);
    resource={};
}
void FOpenGLMeshUploadAdapter::Abandon(FGPUMeshResource& resource) noexcept { resource={}; }

UHardwareRasterizer::~UHardwareRasterizer() noexcept
{
    Shutdown();
}

void UHardwareRasterizer::UploadMaterial(const FRenderMeshInstance& instance,
                                        const FResolvedRenderMaterial& material,
                                        std::uint32_t materialIdentity, FRHITexture* texture,
                                        FBaseShader::FParameters& params) const
{
    params.uAlbedo=material.albedo; params.uAmbient=material.ambient;
    params.uSpecular=material.specularColor; params.uEmissive=material.emissive;
    params.uShininess=material.shininess; params.uMirrorFactor=material.mirrorFactor;
    params.uMaterialIdentity=materialIdentity; params.uUVTiling=instance.uvTiling;
    bool repeat=true;
    if (material.source) { params.uUVTiling*=material.source->uvTiling; repeat=material.source->wrapMode==EWrapMode::Repeat; }
    params.uRepeatDiffuseTexture=repeat ? 1 : 0; params.uHasDiffuseTexture=texture ? 1 : 0;
    params.uDiffuseTexture=texture;
}

bool UHardwareRasterizer::Init(std::uint64_t generation, std::string* diagnostic)
{
    if (generation == 0 || generation != ActiveRenderTargetContextGeneration()) {
        if (diagnostic) *diagnostic = "Hardware raster initialization context generation does not match the active context";
        return false;
    }
    if (!ownedDevice_ || ownedDevice_->ContextGeneration() != generation)
        ownedDevice_ = std::make_unique<FOpenGLDevice>(generation);
    return Init(*ownedDevice_, generation, diagnostic);
}

bool UHardwareRasterizer::Init(FRHIDevice& device, std::uint64_t generation, std::string* diagnostic)
{
    if (!generation || generation != ActiveRenderTargetContextGeneration() || device.ContextGeneration() != generation) {
        if (diagnostic) *diagnostic = "Hardware raster initialization context generation does not match the active context";
        return false;
    }
    if (program_ && contextGeneration_ == generation && device_ == &device) return true;
    if (program_) { ClearMaterialTextures(); program_ = depthProgram_ = 0; }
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
    depthPipeline_=&depth.Pipeline(); opaquePipeline_=&base.Pipeline();
    auto translucent=FBaseShader::Description(); translucent.depthWrite=true; translucent.depthCompare=ERHIDepthCompare::Less;
    translucentPipeline_=device.GetOrCreatePipeline(translucent,error);
    if (!translucentPipeline_) { if (diagnostic) *diagnostic=error; depthPipeline_=opaquePipeline_=nullptr; contextGeneration_=0; device_=nullptr; return false; }
    program_=opaquePipeline_->NativeHandle(); depthProgram_=depthPipeline_->NativeHandle();
    if (diagnostic) diagnostic->clear(); return true;
}

void UHardwareRasterizer::Shutdown() noexcept
{
    ClearMaterialTextures();
    program_=depthProgram_=0; depthPipeline_=opaquePipeline_=translucentPipeline_=nullptr;
    contextGeneration_=0; pointLightLimit_=0; device_=nullptr; ownedDevice_.reset();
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
            const auto sampling=TextureSamplingPolicyForContext(contextGeneration,requestedAnisotropy);
            const float effective=sampling.EffectiveAnisotropy();
            if(sampling.anisotropySupported && it->second.effectiveAnisotropy!=effective) {
                if (!device.UpdateTextureAnisotropy(*texture,effective) || !commands.CheckError("Material texture anisotropy update",diagnostic)) return false;
                it->second.effectiveAnisotropy=effective;
            }
            return true;
        }
    }
    if(!device.DrainErrors()) { diagnostic="Material texture upload could not drain the pre-existing error queue"; ++materialTextureUploadFailures_; return false; }
    const auto sampling=TextureSamplingPolicyForContext(contextGeneration,requestedAnisotropy);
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

void UHardwareRasterizer::ReleaseUnusedMaterialTextures() noexcept
{
    for(auto it=materialTextures_.begin();it!=materialTextures_.end();) {
        if(it->second.lastUsedFrame==materialTextureFrame_) { ++it; continue; }
        if(it->second.texture && contextGeneration_==ActiveRenderTargetContextGeneration()) ++releasedResources_;
        it=materialTextures_.erase(it);
    }
}
void UHardwareRasterizer::ClearMaterialTextures() noexcept
{
    if(contextGeneration_ && contextGeneration_==ActiveRenderTargetContextGeneration())
        for(auto& p:materialTextures_) if(p.second.texture) ++releasedResources_;
    materialTextures_.clear(); materialSignaturesThisFrame_.clear();
}

std::uint64_t UHardwareRasterizer::ResourceIdentity() const
{
    std::uint64_t value = (1469598103934665603ull ^ program_) * 1099511628211ull;
    value = (value ^ depthProgram_) * 1099511628211ull;
    for (const auto& entry : materialTextures_)
    {
        value = (value ^ (entry.second.texture ? entry.second.texture->NativeHandle() : 0)) * 1099511628211ull;
        value = (value ^ entry.second.signature) * 1099511628211ull;
    }
    return value;
}

namespace
{
void BindMesh(FRHICommandList& commands, const FMeshRenderData& data)
{
    commands.SetVertexInput(*data.vertexBuffer, data.layout, data.indexBuffer.get());
}
FRHIRenderPassDesc GeometryPass(UHardwareGBuffer& gbuffer, bool clear)
{
    FRHIRenderPassDesc pass; pass.framebuffer=gbuffer.Framebuffer(); pass.width=gbuffer.Width(); pass.height=gbuffer.Height();
    const float values[8][4]={{0,0,0,0},{0,0,1,0},{0,0,1,2},{1,1,1,0},{0,0,0,0},{0,0,0,0},{0,0,0,0},{0,0,0,0}};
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
    FOpenGLCommandList commands(generation);
    return RenderDepthPrePass(scene,meshCache,gbuffer,generation,*device_,commands,diagnostic)
        && RenderBasePass(scene,quality,meshCache,gbuffer,generation,*device_,commands,diagnostic);
}
bool UHardwareRasterizer::RenderDepthPrePass(const FRenderScene& scene, UGPUMeshCache& cache,
                                              UHardwareGBuffer& gbuffer, std::uint64_t generation, std::string* diagnostic)
{
    if (!Init(generation,diagnostic)) return false;
    FScopedOwnedDevice scopedDevice(cache, *device_);
    FOpenGLCommandList commands(generation);
    return RenderDepthPrePass(scene,cache,gbuffer,generation,*device_,commands,diagnostic);
}
bool UHardwareRasterizer::RenderBasePass(const FRenderScene& scene, const FRenderQuality& quality,
                                         UGPUMeshCache& cache, UHardwareGBuffer& gbuffer,
                                         std::uint64_t generation, std::string* diagnostic)
{
    if (!Init(generation,diagnostic)) return false;
    FScopedOwnedDevice scopedDevice(cache, *device_);
    FOpenGLCommandList commands(generation);
    return RenderBasePass(scene,quality,cache,gbuffer,generation,*device_,commands,diagnostic);
}
bool UHardwareRasterizer::RenderDepthPrePass(const FRenderScene& scene, UGPUMeshCache& cache,
                                              UHardwareGBuffer& gbuffer, std::uint64_t generation,
                                              FRHIDevice& device, FRHICommandList& commands, std::string* diagnostic)
{
    if ((!program_ || contextGeneration_!=generation || device_!=&device) && !Init(device,generation,diagnostic)) return false;
    if (!generation || generation!=ActiveRenderTargetContextGeneration() || !gbuffer.IsComplete() || gbuffer.ContextGeneration()!=generation) {
        if(diagnostic) *diagnostic="Hardware depth G-buffer or context is invalid"; return false;
    }
    cache.SetDevice(&device);
    commands.BeginRenderPass(GeometryPass(gbuffer,true)); FEndPass end{commands}; commands.SetPipeline(*depthPipeline_);
    FDepthShader::FParameters params; SceneMatrices(scene,params.uView,params.uProjection);
    TShaderRef<FDepthShader> shader(*device.GlobalShaderMap());
    try {
        for(const auto* instance:FrontToBack(scene)) {
            if(!instance->mesh || !ValidMesh(*instance->mesh)) continue;
            const auto& resource=cache.Acquire(*instance->mesh,generation);
            if(!resource.vao || !resource.indexCount) continue;
            BindMesh(commands,*instance->mesh->RenderData()); params.uModel=instance->modelTransform;
            commands.SetParameters(shader.Pipeline(),&params,shader.Layout());
            const std::size_t count=resource.indexCount/3;
            const bool mapped=instance->triangleMaterialSlots && instance->triangleMaterialSlotCount>=count;
            for(std::size_t first=0;first<count;) {
                const auto slot=mapped ? (*instance->triangleMaterialSlots)[first] : 0u;
                std::size_t endTriangle=first+1;
                if(mapped) while(endTriangle<count && (*instance->triangleMaterialSlots)[endTriangle]==slot) ++endTriangle;
                else endTriangle=count;
                std::uint32_t identity=0;
                if(MaterialFor(*instance,slot,identity).blendMode==EMaterialBlendMode::Opaque)
                    commands.DrawIndexed(static_cast<std::uint32_t>((endTriangle-first)*3),static_cast<std::uint32_t>(first*3));
                first=endTriangle;
            }
        }
    } catch(const std::exception& error) { if(diagnostic) *diagnostic=std::string("Hardware depth geometry failed: ")+error.what(); return false; }
    if(diagnostic) diagnostic->clear(); return true;
}
bool UHardwareRasterizer::RenderBasePass(const FRenderScene& scene, const FRenderQuality& quality,
                                         UGPUMeshCache& cache, UHardwareGBuffer& gbuffer, std::uint64_t generation,
                                         FRHIDevice& device, FRHICommandList& commands, std::string* diagnostic)
{
    if ((!program_ || contextGeneration_!=generation || device_!=&device) && !Init(device,generation,diagnostic)) return false;
    if (!generation || generation!=ActiveRenderTargetContextGeneration() || !gbuffer.IsComplete() || gbuffer.ContextGeneration()!=generation) {
        if(diagnostic) *diagnostic="Hardware raster G-buffer or context is invalid"; return false;
    }
    cache.SetDevice(&device);
    commands.BeginRenderPass(GeometryPass(gbuffer,false)); FEndPass end{commands}; commands.SetPipeline(*opaquePipeline_);
    ++materialTextureFrame_; materialSignaturesThisFrame_.clear();
    if(materialTextureFrame_==0) { ClearMaterialTextures(); materialTextureFrame_=1; }
    FBaseShader::FParameters params; params.uEye=scene.camera.eye;
    const int lights=std::min<int>(pointLightLimit_,static_cast<int>(scene.pointLights.size()));
    params.uPointLightCount=lights;
    for(int i=0;i<lights;++i) {
        params.uPointLightPositions[i]=scene.pointLights[static_cast<std::size_t>(i)].worldPosition;
        params.uPointLightSources[i]=scene.pointLights[static_cast<std::size_t>(i)].sourceIntensity;
    }
    SceneMatrices(scene,params.uView,params.uProjection);
    TShaderRef<FBaseShader> shader(*device.GlobalShaderMap());
    FRHITextureDesc emptyDesc; FOpenGLExternalTexture emptyTexture(emptyDesc,0);
    try {
        const auto sorted=FrontToBack(scene); bool hasTranslucent=false;
        for(int phase=0;phase<2 && (phase==0 || hasTranslucent);++phase)
        for(std::size_t index=0;index<scene.meshes.size();++index) {
            const auto& instance=phase==0 ? *sorted[index] : scene.meshes[index];
            if(!instance.mesh || !ValidMesh(*instance.mesh)) continue;
            const auto& resource=cache.Acquire(*instance.mesh,generation); if(!resource.vao || !resource.indexCount) continue;
            BindMesh(commands,*instance.mesh->RenderData());
            params.uModel=instance.modelTransform; params.uNormalTransform=instance.normalTransform;
            params.uShadingModel=static_cast<int>(instance.shadingModel); params.uObjectIdentity=instance.objectIdentity;
            const std::size_t count=resource.indexCount/3;
            for(std::size_t first=0;first<count;) {
                const bool mapped=instance.triangleMaterialSlots && instance.triangleMaterialSlotCount>=count;
                const auto slot=mapped ? (*instance.triangleMaterialSlots)[first] : 0u;
                std::size_t endTriangle=first+1;
                if(mapped) while(endTriangle<count && (*instance.triangleMaterialSlots)[endTriangle]==slot) ++endTriangle;
                else endTriangle=count;
                std::uint32_t identity=0; const auto& material=MaterialFor(instance,slot,identity);
                const bool opaque=material.blendMode==EMaterialBlendMode::Opaque;
                if(phase==0 && !opaque) hasTranslucent=true;
                if(opaque!=(phase==0)) { first=endTriangle; continue; }
                FRHIGraphicsPipeline& pipeline=opaque ? *opaquePipeline_ : *translucentPipeline_;
                commands.SetPipeline(pipeline);
                FRHITexture* texture=nullptr; std::string error;
                if(!ResolveMaterialTexture(material.source,generation,quality.anisotropy,texture,device,commands,error)) {
                    ReleaseUnusedMaterialTextures(); if(diagnostic) *diagnostic=error; return false;
                }
                UploadMaterial(instance,material,identity,texture,params);
                if (!params.uDiffuseTexture) params.uDiffuseTexture=&emptyTexture;
                commands.SetParameters(pipeline,&params,shader.Layout());
                commands.DrawIndexed(static_cast<std::uint32_t>((endTriangle-first)*3),static_cast<std::uint32_t>(first*3));
                ++indexedDrawCalls_; first=endTriangle;
            }
        }
    } catch(const std::exception& error) { if(diagnostic) *diagnostic=std::string("Hardware raster geometry failed: ")+error.what(); return false; }
    ReleaseUnusedMaterialTextures(); std::string error;
    if(!commands.CheckError("Hardware raster geometry",error)) { if(diagnostic) *diagnostic=error; return false; }
    if(diagnostic) diagnostic->clear(); return true;
}
