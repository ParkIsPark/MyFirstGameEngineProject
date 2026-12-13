#pragma once

#include "FGPUMeshResource.h"
#include "FRHIDevice.h"
#include "FRHICommandList.h"
#include "FShaderType.h"

#include <array>
#include <memory>
#include <cstdint>
#include <string>
#include <unordered_map>

struct FRenderScene;
struct FEnvironmentIBLTextures;
struct FRenderCamera;
struct FCompiledGlobalShader;
struct FRenderQuality;
struct FRenderMeshInstance;
struct FResolvedRenderMaterial;
struct Material;
struct FMaterialTexturePixels;
class UGPUMeshCache;
class UHardwareGBuffer;

class FRHIMeshUploadAdapter final : public IMeshGPUUploadAdapter
{
public:
    std::uint64_t ActiveContextGeneration() const noexcept override;
    void SetDevice(FRHIDevice* device) noexcept override { device_ = device; }
    FRHIDevice* GetDevice() const noexcept override { return device_; }
    void TransferBuffers(FMeshRenderData& data) override;
    bool ReuploadRenderData(FGPUMeshResource&, const FMeshGPUUploadView&,
                            FMeshRenderData&, std::string&) noexcept override;
    bool ReuploadVertexRange(FGPUMeshResource&, const FMeshGPUUploadView&, FMeshRenderData&,
                             std::size_t, std::size_t, std::size_t&, std::string&) noexcept override;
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
    bool RenderDepthPrePass(const FRenderScene&, UGPUMeshCache&, FRHITexture& depth,
                            std::uint64_t, FRHIDevice&, FRHICommandList&, bool includeTranslucent, std::string* diagnostic = nullptr);
    bool RenderForwardBasePass(const FRenderScene&, const FRenderQuality&, UGPUMeshCache&,
                               FRHITexture& color, FRHITexture& depth, FRHITexture* sky,
                               std::uint64_t, FRHIDevice&, FRHICommandList&, std::string* diagnostic = nullptr,
                               const FShadowParameters* shadow = nullptr);
    static bool HasTranslucency(const FRenderScene&);
    bool RenderTranslucency(const FRenderScene&, const FRenderQuality&, UGPUMeshCache&,
                            FRHITexture& color, FRHITexture& depth, FRHITexture* sky,
                            const FEnvironmentIBLTextures&, const FShadowParameters&,
                            std::uint64_t, FRHIDevice&, FRHICommandList&, std::string*);
    bool RenderPointShadow(const FRenderScene&, UGPUMeshCache&, FRHITexture& cube,
                           const glm::vec3& light, float nearPlane, float farPlane, glm::ivec2 receiverSize,
                           std::uint64_t, FRHIDevice&, FRHICommandList&, std::string* diagnostic = nullptr, float radius = 0.f);
    bool RenderShadowDepth(const FRenderScene&, UGPUMeshCache&, FRHITexture& target,
                           const glm::mat4* matrices, glm::ivec2 receiverSize, std::uint64_t, FRHIDevice&, FRHICommandList&, std::string*,
                           const glm::vec3* lightPosition = nullptr, float radius = 0.f);
    bool RenderForwardBackground(const FRenderScene&, const FRenderQuality&, FRHITexture& color,
                                 FRHITexture& depth, FRHITexture* sky, bool depthView,
                                 FRHIDevice&, FRHICommandList&, std::string* diagnostic = nullptr);
    bool RenderEditorGrid(const FRenderScene&, FRHIDevice&, const FCompiledGlobalShader&,
                          FRHICommandList&, std::string* diagnostic = nullptr);

    bool IsReady() const { return opaquePipeline_ != nullptr; }
    FRHIGraphicsPipeline* PipelineForTesting() const { return opaquePipeline_; }
    std::uint64_t ContextGeneration() const { return contextGeneration_; }
    std::uint64_t MaterialTextureUploads() const { return materialTextureUploads_; }
    std::uint64_t MaterialTextureUploadFailures() const { return materialTextureUploadFailures_; }
    std::uint64_t MaterialTextureHashComputations() const { return materialTextureHashComputations_; }
    // Indexed BasePass and translucency draws only; depth PrePass draws are excluded.
    std::uint64_t IndexedDrawCalls() const { return indexedDrawCalls_; }
    std::uint64_t ShadowDrawCalls() const { return shadowDrawCalls_; }
    void ResetShadowCullStats() { shadowCulledDraws_ = sunShadowCulledDraws_ = 0; pointShadowCulledDrawsByFace_.fill(0); }
    std::uint64_t ShadowCulledDraws() const { return shadowCulledDraws_; }
    std::uint64_t SunShadowCulledDraws() const { return sunShadowCulledDraws_; }
    const std::array<std::uint64_t, 6>& PointShadowCulledDrawsByFace() const { return pointShadowCulledDrawsByFace_; }
    std::uint64_t InstancesDrawn() const { return instancesDrawn_; }
    std::uint64_t InstanceBufferUploads() const { return instanceBufferUploads_; }
    std::uint64_t ResourceAllocations() const { return resourceAllocations_; }
    std::uint64_t ReleasedResources() const { return releasedResources_; }
    std::uint64_t ResourceIdentity() const;
    std::size_t OwnedMaterialTextureCount() const { return materialTextures_.size() + additionalTextures_.size(); }
    FRHITexture* MaterialTextureForTesting(const Material* material) const
    {
        const auto found = materialTextures_.find(material);
        return found == materialTextures_.end() ? nullptr : found->second.texture.get();
    }
    void InjectNextMaterialTextureUploadFailureForTesting() {
        failNextMaterialTextureUploadForTesting_ = true;
    }

private:
    enum class EPatchPass { Depth, DepthOnly, Base, Translucent, Forward, ForwardTranslucent, AlphaPhong, AlphaPbr, Count };
    struct FPatchPipeline {
        FRHIGraphicsPipeline* pipeline = nullptr;
        FShaderParameterLayout layout;
    };
    std::array<std::array<FPatchPipeline, 3>, static_cast<std::size_t>(EPatchPass::Count)> patches_{};
    std::array<std::array<FPatchPipeline, 3>, 2> alphaPipelines_{};
    void BindPatch(const FRenderCamera&, EPatchPass, std::size_t winding, const FResolvedRenderMaterial&,
                   const FRHIRenderPassDesc&, const glm::mat4&, FRHICommandList&,
                   const FForwardShader::FParameters* base = nullptr,
                   const glm::mat4* receiver = nullptr, glm::ivec2 receiverSize = glm::ivec2(0));
    bool RenderDepthToPass(const FRenderScene&, UGPUMeshCache&, const FRHIRenderPassDesc&,
                           std::uint64_t, FRHIDevice&, FRHICommandList&, bool includeTranslucent, std::string*);
    bool RenderBaseToPass(const FRenderScene&, const FRenderQuality&, UGPUMeshCache&, const FRHIRenderPassDesc&,
                          FRHITexture* sky, bool forward, std::uint64_t, FRHIDevice&, FRHICommandList&, std::string*,
                          const FShadowParameters* shadow = nullptr, const FEnvironmentIBLTextures* translucency = nullptr);
    void UploadMaterial(const FResolvedRenderMaterial& material,
                        FRHITexture* texture, FBaseShader::FParameters& params) const;
    bool ResolveMaterialTexture(const Material* material,
                                std::uint64_t contextGeneration,
                                float requestedAnisotropy,
                                FRHITexture*& texture, FRHIDevice& device, FRHICommandList& commands,
                                std::string& diagnostic);
    bool ResolveAdditionalTexture(const FMaterialTexturePixels&, std::uint64_t, bool, float,
                                  FRHITexture*&, FRHIDevice&, FRHICommandList&, std::string&);
    void ReleaseUnusedMaterialTextures() noexcept;
    void ReleaseUnusedAdditionalTextures() noexcept;
    void ClearMaterialTextures() noexcept;
    std::unique_ptr<FRHIDevice> ownedDevice_;
    FRHIDevice* device_ = nullptr;
    FRHIGraphicsPipeline* depthPipeline_ = nullptr;
    FRHIGraphicsPipeline* forwardDepthPipeline_ = nullptr;
    FRHIGraphicsPipeline* opaquePipeline_ = nullptr;
    FRHIGraphicsPipeline* translucentPipeline_ = nullptr;
    FRHIGraphicsPipeline* forwardOpaquePipeline_ = nullptr;
    FRHIGraphicsPipeline* forwardTranslucentPipeline_ = nullptr;
    std::array<FRHIGraphicsPipeline*,3> depthVariants_{}, forwardDepthVariants_{};
    std::array<FRHIGraphicsPipeline*,3> shadowVariants_{};
    std::array<FRHIGraphicsPipeline*,3> opaqueVariants_{}, translucentVariants_{};
    std::array<FRHIGraphicsPipeline*,3> forwardOpaqueVariants_{}, forwardTranslucentVariants_{};
    static constexpr int ShaderPointLightCapacity = 16;
    std::uint64_t contextGeneration_ = 0;
    struct FMaterialTextureResource
    {
        std::unique_ptr<FRHITexture> texture;
        std::uint64_t signature = 0;
        std::uint64_t lastUsedFrame = 0;
        float effectiveAnisotropy = 1.0f;
    };
    std::unordered_map<const Material*, FMaterialTextureResource> materialTextures_;
    std::unordered_map<const FMaterialTexturePixels*, FMaterialTextureResource> additionalTextures_;
    std::unordered_map<const Material*, std::uint64_t> materialSignaturesThisFrame_;
    std::uint64_t materialTextureFrame_ = 0;
    std::uint64_t materialTextureUploads_ = 0;
    std::uint64_t indexedDrawCalls_ = 0;
    std::uint64_t shadowDrawCalls_ = 0;
    std::uint64_t shadowCulledDraws_ = 0;
    std::uint64_t sunShadowCulledDraws_ = 0;
    std::array<std::uint64_t, 6> pointShadowCulledDrawsByFace_{};
    std::uint64_t instancesDrawn_ = 0;
    std::uint64_t instanceBufferUploads_ = 0;
    std::unique_ptr<FRHIBuffer> depthInstances_, baseInstances_, shadowInstances_, alphaInstances_;
    std::uint64_t materialTextureUploadFailures_ = 0;
    std::uint64_t materialTextureHashComputations_ = 0;
    std::uint64_t resourceAllocations_ = 0;
    std::uint64_t releasedResources_ = 0;
    bool failNextMaterialTextureUploadForTesting_ = false;
    int pointLightLimit_ = 0;
};
