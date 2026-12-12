#include "FVulkanTexture.h"
#include <algorithm>
VkFormat VulkanTextureFormat(ERHIPixelFormat format) {
    switch (format) {
    case ERHIPixelFormat::SRGBA8: return VK_FORMAT_R8G8B8A8_SRGB;
    case ERHIPixelFormat::BGRA8: return VK_FORMAT_B8G8R8A8_UNORM;
    case ERHIPixelFormat::R8: return VK_FORMAT_R8_UNORM;
    case ERHIPixelFormat::RGB8:
    case ERHIPixelFormat::RGBA8: return VK_FORMAT_R8G8B8A8_UNORM;
    case ERHIPixelFormat::RGB16F:
    case ERHIPixelFormat::RGBA16F: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case ERHIPixelFormat::RGBA32F: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case ERHIPixelFormat::RG32UI: return VK_FORMAT_R32G32_UINT;
    case ERHIPixelFormat::Depth24: return VK_FORMAT_D32_SFLOAT;
    }
    return VK_FORMAT_UNDEFINED;
}

FVulkanTexture::~FVulkanTexture() {
    if (ownsImage_ && owner_ && owner_->device && owner_->generation == generation_ && handles_.image) {
        const auto image = handles_.image;
        owner_->retiredImages.push_back({std::move(handles_), owner_->submittedSerial + (owner_->frameActive ? 1u : 0u)});
        auto& live = owner_->liveImages;
        live.erase(std::remove_if(live.begin(), live.end(), [&](const auto& item) { return item.image == image; }), live.end());
    }
}
void DestroyImage(VkDevice device, const FImageHandles& image) {
    for (auto view : image.storageMips) if (view) vkDestroyImageView(device, view, nullptr);
    for (auto face : image.faces) if (face) vkDestroyImageView(device, face, nullptr);
    if (image.view) vkDestroyImageView(device, image.view, nullptr);
    if (image.image) vkDestroyImage(device, image.image, nullptr);
    if (image.memory) vkFreeMemory(device, image.memory, nullptr);
}
bool CreateNativeImage(FBufferOwner& owner, VkExtent2D extent, VkFormat format, VkImageUsageFlags usage,
                       VkImageAspectFlags aspect, FImageHandles& out, uint32_t mipLevels, bool cube, uint32_t arrayLayers) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format; info.extent = {extent.width, extent.height, 1}; info.mipLevels = mipLevels; info.arrayLayers = cube ? 6u : (std::max)(1u,arrayLayers);
    if (cube) info.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    info.samples = VK_SAMPLE_COUNT_1_BIT; info.tiling = VK_IMAGE_TILING_OPTIMAL; info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE; info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(owner.device, &info, nullptr, &out.image) != VK_SUCCESS) return false;
    VkMemoryRequirements req{}; vkGetImageMemoryRequirements(owner.device, out.image, &req);
    VkPhysicalDeviceMemoryProperties memory{}; vkGetPhysicalDeviceMemoryProperties(owner.physical, &memory);
    uint32_t type = memory.memoryTypeCount;
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if ((req.memoryTypeBits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) { type = i; break; }
    if (type == memory.memoryTypeCount) { DestroyImage(owner.device, out); out = {}; return false; }
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; allocate.allocationSize = req.size; allocate.memoryTypeIndex = type;
    if (vkAllocateMemory(owner.device, &allocate, nullptr, &out.memory) != VK_SUCCESS ||
        vkBindImageMemory(owner.device, out.image, out.memory, 0) != VK_SUCCESS) { DestroyImage(owner.device, out); out = {}; return false; }
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; view.image = out.image; view.viewType = cube ? VK_IMAGE_VIEW_TYPE_CUBE : arrayLayers ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    view.format = format; view.subresourceRange = {aspect, 0, mipLevels, 0, info.arrayLayers};
    if (vkCreateImageView(owner.device, &view, nullptr, &out.view) != VK_SUCCESS) { DestroyImage(owner.device, out); out = {}; return false; }
    if (cube) for (uint32_t face=0; face<6; ++face) {
        view.viewType=VK_IMAGE_VIEW_TYPE_2D; view.subresourceRange={aspect,0,1,face,1};
        if (vkCreateImageView(owner.device,&view,nullptr,&out.faces[face]) != VK_SUCCESS) { DestroyImage(owner.device,out); out={}; return false; }
    }
    if ((usage & VK_IMAGE_USAGE_STORAGE_BIT) && (cube || mipLevels > 1)) {
        // Compute writes one mip through a 2D array view of the six cube faces.
        if (cube) view.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        out.storageMips.resize(mipLevels);
        for (uint32_t mip = 0; mip < mipLevels; ++mip) {
            view.subresourceRange = {aspect, mip, 1, 0, info.arrayLayers};
            if (vkCreateImageView(owner.device, &view, nullptr, &out.storageMips[mip]) != VK_SUCCESS) {
                DestroyImage(owner.device, out); out = {}; return false;
            }
        }
    }
    return true;
}

void TransitionImage(VkCommandBuffer command, VkImage image, VkImageAspectFlags aspect, uint32_t baseMip, uint32_t levels,
                     VkImageLayout oldLayout, VkImageLayout newLayout, uint32_t layers) {
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = oldLayout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_PIPELINE_STAGE_2_NONE : VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.srcAccessMask = oldLayout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    barrier.oldLayout = oldLayout; barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image; barrier.subresourceRange = {aspect, baseMip, levels, 0, layers};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dependency.imageMemoryBarrierCount = 1; dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(command, &dependency);
}
