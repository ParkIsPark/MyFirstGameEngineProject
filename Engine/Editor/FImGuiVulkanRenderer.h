#pragma once

#include "../RHI/Vulkan/VulkanInclude.h"
#include <cstdint>
#include <memory>
#include <string>

class FVulkanDevice;
class FRHITexture;
struct ImDrawData;
struct FImGuiTextureStats { std::uint64_t registered=0, released=0, live=0, pending=0; };

class FImGuiVulkanRenderer {
public:
    bool Init(FVulkanDevice&, std::string& diagnostic);
    void Shutdown();
    void NewFrame();
    bool Render(ImDrawData*, FVulkanDevice&);
    bool RenderToTarget(ImDrawData*, FVulkanDevice&, FRHITexture&);
    std::uint64_t RegisterTexture(FRHITexture&);
    void ReleaseTexture(std::uint64_t, std::uint64_t retireSerial);
    static FImGuiVulkanRenderer* ActiveFor(FVulkanDevice&);
    FImGuiTextureStats TextureStats() const;
private:
    struct FTextureState;
    void CollectRetired();
    FVulkanDevice* device_ = nullptr;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    VkSampler textureSampler_ = VK_NULL_HANDLE;
    std::shared_ptr<FTextureState> textureState_;
    VkFormat colorFormat_ = VK_FORMAT_UNDEFINED;
};
