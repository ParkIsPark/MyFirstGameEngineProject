#pragma once
#include "../RHIResources.h"
#include <memory>
#include <vector>
#include "VulkanInclude.h"
VkFormat VulkanTextureFormat(ERHIPixelFormat format);
struct FBufferHandles { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; };
struct FImageHandles {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkImageView faces[6]{};
    std::vector<VkImageView> storageMips;
};
struct FBufferOwner {
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    uint64_t generation = 0;
    struct FRetired { FBufferHandles handles; uint64_t afterSerial; };
    std::vector<FRetired> retired;
    std::vector<FBufferHandles> live;
    struct FRetiredImage { FImageHandles handles; uint64_t afterSerial; };
    std::vector<FRetiredImage> retiredImages;
    std::vector<FImageHandles> liveImages;
    uint64_t submittedSerial = 0;
    uint32_t pendingUploads = 0;
    bool frameActive = false;
    uint64_t releaseCount = 0;
    uint64_t imageReleaseCount = 0;
};
class FVulkanTexture final : public FRHITexture {
public:
    FVulkanTexture(const FRHITextureDesc& desc, std::shared_ptr<FBufferOwner> owner, FImageHandles handles, uint32_t levels, bool ownsImage = true)
        : FRHITexture(desc), owner_(std::move(owner)), handles_(handles), generation_(owner_->generation), mipLevels(levels), ownsImage_(ownsImage) {}
    ~FVulkanTexture() override;
    unsigned NativeHandle() const override { return 0; }
    bool IsValidFor(const std::shared_ptr<FBufferOwner>& owner) const { return owner_ == owner && owner_->device && owner_->generation == generation_; }
    FImageHandles handles_{};
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t mipLevels = 1;
    float anisotropy = 1.0f;
private:
    std::shared_ptr<FBufferOwner> owner_;
    uint64_t generation_;
    bool ownsImage_ = true;
};

void DestroyImage(VkDevice device, const FImageHandles& image);
bool CreateNativeImage(FBufferOwner& owner, VkExtent2D extent, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, FImageHandles& out, uint32_t mipLevels = 1, bool cube = false, uint32_t arrayLayers = 0);
void TransitionImage(VkCommandBuffer command, VkImage image, VkImageAspectFlags aspect, uint32_t baseMip, uint32_t levels, VkImageLayout oldLayout, VkImageLayout newLayout, uint32_t layers = 1);
