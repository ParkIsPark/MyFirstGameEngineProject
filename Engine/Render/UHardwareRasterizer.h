#pragma once

#include "FGPUMeshResource.h"
#include "FRHIDevice.h"
#include "FRHICommandList.h"

#include <array>
#include <memory>
#include <cstdint>
#include <string>
#include <unordered_map>

struct FRenderScene;
struct FRenderQuality;
struct FRenderMeshInstance;
struct FResolvedRenderMaterial;
struct Material;
class UGPUMeshCache;
class UHardwareGBuffer;

class FOpenGLMeshUploadAdapter final : public IMeshGPUUploadAdapter
{
public:
    std::uint64_t ActiveContextGeneration() const noexcept override;
    void SetDevice(FRHIDevice* device) noexcept override { device_ = device; }
    FRHIDevice* GetDevice() const noexcept override { return device_; }
    void TransferBuffers(FMeshRenderData& data) override;
    bool ReuploadRenderData(FGPUMeshResource&, const FMeshGPUUploadView&,
                            FMeshRenderData&, std::string&) noexcept override;
    FGPUMeshResource CreateAndUpload(const FMeshGPUUploadView& upload,
                                     std::uint64_t contextGeneration) override;
    bool Reupload(FGPUMeshResource& resource,
                  const FMeshGPUUploadView& upload,
                  std::string& diagnostic) noexcept override;
    void Destroy(FGPUMeshResource& resource) noexcept override;
    void Abandon(FGPUMeshResource& resource) noexcept override;
private:
    FRHIDevice* device_ = nullptr;
    std::unique_ptr<FRHIBuffer> pendingVertices_, pendingIndices_;
};
class UHardwareRasterizer
{
public:
    UHardwareRasterizer() = default;
    ~UHardwareRasterizer() noexcept;
    UHardwareRasterizer(const UHardwareRasterizer&) = delete;
    UHardwareRasterizer& operator=(const UHardwareRasterizer&) = delete;

    bool Init(std::uint64_t contextGeneration,
              std::string* diagnostic = nullptr);
    bool Init(FRHIDevice& device, std::uint64_t contextGeneration,
              std::string* diagnostic = nullptr);
    void Shutdown() noexcept;
    bool RenderGeometry(const FRenderScene& scene,
                        UGPUMeshCache& meshCache,
                        UHardwareGBuffer& gbuffer,
                        std::uint64_t contextGeneration,
                        std::string* diagnostic = nullptr);
    bool RenderGeometry(const FRenderScene& scene,
                        const FRenderQuality& quality,
                        UGPUMeshCache& meshCache,
                        UHardwareGBuffer& gbuffer,
                        std::uint64_t contextGeneration,
                        std::string* diagnostic = nullptr);

    // DepthPrePass and BasePass share the GL error boundary: BasePass checks
    // the accumulated errors; a texture upload can drain pre-existing errors.
    // A standalone DepthPrePass call does not check GL errors.
    bool RenderDepthPrePass(const FRenderScene& scene, UGPUMeshCache& meshCache,
                            UHardwareGBuffer& gbuffer, std::uint64_t contextGeneration,
                            std::string* diagnostic = nullptr);
    bool RenderDepthPrePass(const FRenderScene& scene, UGPUMeshCache& meshCache,
                            UHardwareGBuffer& gbuffer, std::uint64_t contextGeneration,
                            FRHIDevice& device, FRHICommandList& commands, std::string* diagnostic = nullptr);
    bool RenderBasePass(const FRenderScene& scene, const FRenderQuality& quality,
                        UGPUMeshCache& meshCache, UHardwareGBuffer& gbuffer,
                        std::uint64_t contextGeneration, std::string* diagnostic = nullptr);

    bool RenderBasePass(const FRenderScene& scene, const FRenderQuality& quality,
                        UGPUMeshCache& meshCache, UHardwareGBuffer& gbuffer,
                        std::uint64_t contextGeneration, FRHIDevice& device,
                        FRHICommandList& commands, std::string* diagnostic = nullptr);

    bool IsReady() const { return program_ != 0; }
    unsigned Program() const { return program_; }
    std::uint64_t ContextGeneration() const { return contextGeneration_; }
    std::uint64_t MaterialTextureUploads() const { return materialTextureUploads_; }
    std::uint64_t MaterialTextureUploadFailures() const { return materialTextureUploadFailures_; }
    std::uint64_t MaterialTextureHashComputations() const { return materialTextureHashComputations_; }
    // Indexed BasePass draws only; depth PrePass draws are excluded.
    std::uint64_t IndexedDrawCalls() const { return indexedDrawCalls_; }
    std::uint64_t ResourceAllocations() const { return resourceAllocations_; }
    std::uint64_t ReleasedResources() const { return releasedResources_; }
    std::uint64_t ResourceIdentity() const;
    std::size_t OwnedMaterialTextureCount() const { return materialTextures_.size(); }
    unsigned MaterialTextureForTesting(const Material* material) const
    {
        const auto found = materialTextures_.find(material);
        return found == materialTextures_.end() ? 0u : found->second.texture ? found->second.texture->NativeHandle() : 0u;
    }
    void InjectNextMaterialTextureUploadFailureForTesting() {
        failNextMaterialTextureUploadForTesting_ = true;
    }

private:
    void UploadMaterial(const FRenderMeshInstance& instance,
                        const FResolvedRenderMaterial& material,
                        std::uint32_t materialIdentity, const FRHITexture* texture, FRHICommandList& commands) const;
    bool ResolveMaterialTexture(const Material* material,
                                std::uint64_t contextGeneration,
                                float requestedAnisotropy,
                                FRHITexture*& texture, FRHIDevice& device, FRHICommandList& commands,
                                std::string& diagnostic);
    void ReleaseUnusedMaterialTextures() noexcept;
    void ClearMaterialTextures() noexcept;
    std::unique_ptr<FRHIDevice> ownedDevice_;
    FRHIDevice* device_ = nullptr;
    FRHIGraphicsPipeline* depthPipeline_ = nullptr;
    FRHIGraphicsPipeline* opaquePipeline_ = nullptr;
    FRHIGraphicsPipeline* translucentPipeline_ = nullptr;
    unsigned program_ = 0;
    unsigned depthProgram_ = 0;
    int depthModel_ = -1, depthView_ = -1, depthProjection_ = -1;
    static constexpr int ShaderPointLightCapacity = 16;
    struct FUniformLocations
    {
        int eye = -1, view = -1, projection = -1, pointLightCount = -1;
        int model = -1, normalTransform = -1, shadingModel = -1, objectIdentity = -1;
        int albedo = -1, ambient = -1, specular = -1, emissive = -1;
        int shininess = -1, mirrorFactor = -1, materialIdentity = -1;
        int uvTiling = -1, repeatDiffuseTexture = -1, hasDiffuseTexture = -1;
        int diffuseTexture = -1;
        struct FPointLight
        {
            int position = -1;
            int source = -1;
        };
        std::array<FPointLight, ShaderPointLightCapacity> pointLights{};
    } uniforms_;
    std::uint64_t contextGeneration_ = 0;
    struct FMaterialTextureResource
    {
        std::unique_ptr<FRHITexture> texture;
        std::uint64_t signature = 0;
        std::uint64_t lastUsedFrame = 0;
        float effectiveAnisotropy = 1.0f;
    };
    std::unordered_map<const Material*, FMaterialTextureResource> materialTextures_;
    std::unordered_map<const Material*, std::uint64_t> materialSignaturesThisFrame_;
    std::uint64_t materialTextureFrame_ = 0;
    std::uint64_t materialTextureUploads_ = 0;
    std::uint64_t indexedDrawCalls_ = 0;
    std::uint64_t materialTextureUploadFailures_ = 0;
    std::uint64_t materialTextureHashComputations_ = 0;
    std::uint64_t resourceAllocations_ = 0;
    std::uint64_t releasedResources_ = 0;
    bool failNextMaterialTextureUploadForTesting_ = false;
    int pointLightLimit_ = 0;
};
