#include "FVulkanRetirementTestAccess.h"
#include "FVulkanDevice.h"
#include "FVulkanShader.h"
#include "FVulkanTexture.h"
#include "FVulkanDescriptors.h"
#include "FGlobalShaderMap.h"
#include "VulkanInclude.h"
#include "FConsoleManager.h"
#include "../../Render/RenderingThread.h"
#ifndef GAME_BUILD
#include "../../Editor/FImGuiVulkanRenderer.h"
#endif
#define GLFW_DLL
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <iomanip>
#include <glm/gtc/packing.hpp>
#include <functional>

namespace {
void DestroyBuffer(VkDevice, FBufferHandles);
bool CreateNativeBuffer(FBufferOwner&, VkDeviceSize, VkBufferUsageFlags, VkMemoryPropertyFlags, FBufferHandles&);
class FVulkanBuffer final : public FRHIBuffer {
public:
    FVulkanBuffer(std::size_t size, ERHIBufferUsage usage, std::shared_ptr<FBufferOwner> owner, FBufferHandles handles)
        : FRHIBuffer(size), owner_(std::move(owner)), handles_(handles), generation_(owner_->generation), usage_(usage), capacity_(size) {}
    ~FVulkanBuffer() override {
        if (owner_ && owner_->device && owner_->generation == generation_ && handles_.buffer) {
            // Uploads queued during the active frame are submitted in the following frame.
            owner_->retired.push_back({handles_, owner_->submittedSerial +
                (owner_->frameActive ? 1u : 0u) + (owner_->pendingUploads ? 1u : 0u)});
            auto& live = owner_->live;
            live.erase(std::remove_if(live.begin(), live.end(), [&](const FBufferHandles& h) { return h.buffer == handles_.buffer; }), live.end());
        }
    }
    unsigned NativeHandle() const override { return 0; }
    VkBuffer Handle() const { return handles_.buffer; }
    bool IsValidFor(const std::shared_ptr<FBufferOwner>& owner) const { return owner_ == owner && owner_->device && owner_->generation == generation_; }
    std::uint64_t ActiveContextGeneration() const noexcept override { return owner_ && owner_->device && owner_->generation == generation_ ? generation_ : 0; }
    std::size_t Capacity() const { return capacity_; }
    ERHIBufferUsage Usage() const { return usage_; }
    void SetSize(std::size_t size) { size_ = size; }
    void Replace(FBufferHandles replacement, std::size_t size) {
        owner_->retired.push_back({handles_, owner_->submittedSerial + (owner_->frameActive ? 1u : 0u) + (owner_->pendingUploads ? 1u : 0u)});
        auto& live = owner_->live;
        live.erase(std::remove_if(live.begin(), live.end(), [&](const auto& item) { return item.buffer == handles_.buffer; }), live.end());
        handles_ = replacement; capacity_ = size; size_ = size; live.push_back(replacement);
    }
private:
    std::shared_ptr<FBufferOwner> owner_;
    FBufferHandles handles_;
    uint64_t generation_;
    ERHIBufferUsage usage_;
    std::size_t capacity_;
};
class FVulkanGraphicsPipeline final : public FRHIGraphicsPipeline {
public:
    struct FParameterDestination { uint32_t set, binding, offset, size, arrayStride; bool sampler; bool push = false; };
    using FDestinations = std::vector<std::vector<FParameterDestination>>;
    std::shared_ptr<FDestinations> destinations;
    ERHICullMode cullMode = ERHICullMode::None;
    VkDevice device = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::vector<VkDescriptorSetLayout> descriptorLayouts;
    FVulkanShaderReflection reflection;
    ~FVulkanGraphicsPipeline() override {
        if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        for (auto descriptor : descriptorLayouts) vkDestroyDescriptorSetLayout(device, descriptor, nullptr);
    }
    int UniformLocation(const char* name) const override {
        if (!name) return -1;
        for (const auto& member : reflection.pushConstants) if (member.name == name) return static_cast<int>(member.offset);
        return -1;
    }
    unsigned NativeHandle() const override { return 0; }
};
class FVulkanComputeShader final : public FRHIShader {
public:
    VkDevice device=VK_NULL_HANDLE;
    VkPipeline pipeline=VK_NULL_HANDLE;
    VkPipelineLayout layout=VK_NULL_HANDLE;
    std::vector<VkDescriptorSetLayout> descriptorLayouts;
    FVulkanShaderReflection reflection;
    ~FVulkanComputeShader() override {
        if (pipeline) vkDestroyPipeline(device,pipeline,nullptr);
        if (layout) vkDestroyPipelineLayout(device,layout,nullptr);
        for (auto item:descriptorLayouts) vkDestroyDescriptorSetLayout(device,item,nullptr);
    }
    int UniformLocation(const char* name) const override {
        if (!name) return -1;
        for (size_t i=0;i<reflection.blockMembers.size();++i) if (reflection.blockMembers[i].name==name) return static_cast<int>(i);
        for (size_t i=0;i<reflection.pushConstants.size();++i) if (reflection.pushConstants[i].name==name) return static_cast<int>(reflection.blockMembers.size()+i);
        return -1;
    }
    int TextureUnit(const char* name) const override {
        int unit=0;
        for (const auto& b:reflection.bindings) if (b.descriptorType==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
            if (name && b.name==name) return unit;
            ++unit;
        }
        return -1;
    }
};
}

struct FVulkanDevice::FState {
    GLFWwindow* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    bool tessellation = false;
    VkDeviceSize uniformAlignment = 1;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::shared_ptr<FBufferOwner> bufferOwner = std::make_shared<FBufferOwner>();
    VkPipelineCache pipelineCache = VK_NULL_HANDLE;
    std::string pipelineCachePath;
    std::map<std::string, std::unique_ptr<FVulkanGraphicsPipeline>> pipelines;
    std::map<std::string, std::unique_ptr<FVulkanComputeShader>> computePipelines;
    std::map<std::string, std::shared_ptr<FVulkanGraphicsPipeline::FDestinations>> parameterDestinations;
    FGlobalShaderMap shaderMap;
    std::unique_ptr<FRHITexture> whiteTexture;
    std::unique_ptr<FRHITexture> whiteCube;
    std::unique_ptr<FRHITexture> whiteArray, dummyStorage;
    std::map<std::string, VkSampler> samplers;
    uint64_t generation = 0;
    uint32_t lastDrainedMessages = 0;
    struct FUpload { FBufferHandles staging; VkBuffer destination = VK_NULL_HANDLE; VkDeviceSize bytes = 0, offset = 0; };
    std::vector<FUpload> pendingUploads;
    uint32_t family = 0;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<std::unique_ptr<FVulkanTexture>> backbuffers;
    std::vector<VkSemaphore> renderDone;
    std::vector<FImageHandles> offscreenColors, offscreenDepths;
    bool offscreenRendered = false, swapchainRendered = false;
    struct FSlot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer command = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
        std::vector<FBufferHandles> staged;
        struct FUniformBlock { FBufferHandles handles; void* mapped = nullptr; VkDeviceSize capacity = 0, used = 0; };
        std::vector<FUniformBlock> uniformBlocks;
        // Reuse coherent transfer blocks only after waiting for this slot's fence.
        std::vector<FUniformBlock> transfers;
        bool Stage(FBufferOwner& owner, const void* data, VkDeviceSize bytes, VkBuffer& buffer, VkDeviceSize& offset) {
            FUniformBlock* block = nullptr;
            for (auto& candidate : transfers) {
                offset = (candidate.used + 3) & ~VkDeviceSize(3);
                if (offset + bytes <= candidate.capacity) { block = &candidate; break; }
            }
            if (!block) {
                FUniformBlock next{};
                next.capacity = (std::max)(VkDeviceSize(64 * 1024), bytes);
                if (!CreateNativeBuffer(owner, next.capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, next.handles)) return false;
                if (vkMapMemory(owner.device, next.handles.memory, 0, next.capacity, 0, &next.mapped) != VK_SUCCESS) {
                    DestroyBuffer(owner.device, next.handles);
                    return false;
                }
                transfers.push_back(next);
                block = &transfers.back();
                offset = 0;
            }
            std::memcpy(static_cast<uint8_t*>(block->mapped) + offset, data, size_t(bytes));
            block->used = offset + bytes;
            buffer = block->handles.buffer;
            return true;
        }
        std::vector<VkDescriptorPool> descriptorPools;
        uint64_t serial = 0;
    } slots[2];
    uint64_t completedSerial = 0;
    struct FReadback {
        FRHIReadbackCallback callback;
        FRHIReadbackResult result;
        FBufferHandles staging{};
        VkCommandPool pool=VK_NULL_HANDLE;
        VkFence fence=VK_NULL_HANDLE;
        uint64_t serial=0;
        size_t size=0;
    };
    std::vector<FReadback> readbacks;
    std::vector<FRHIReadbackCallback> backbufferReadbacks;
    FRHIReadbackStats readbackStats;
    uint32_t slot = 0, image = 0;
    bool resize = true, begun = false;
    FVulkanCommandList* activeCommands = nullptr;
    bool canCapture = false;
    bool canCopyToSwapchain = false;
    int requestedWidth = 0, requestedHeight = 0;
    std::atomic<uint32_t> validationMessages{0};
    std::atomic<uint32_t> minimizedFrames{0};
};

struct FVulkanCommandList::FBindings {
    struct FBlock { uint32_t set, binding; std::vector<uint8_t> bytes; };
    struct FTexture {
        uint32_t set, binding;
        const FVulkanTexture* texture = nullptr;
        bool cube = false, array = false;
        ERHITextureFilter minFilter = ERHITextureFilter::Nearest;
    };
    struct FStorageBuffer { std::string name; uint32_t binding; FVulkanBuffer* buffer=nullptr; };
    struct FStorageImage {
        std::string name;
        uint32_t binding;
        FVulkanTexture* texture = nullptr;
        VkImageView view = VK_NULL_HANDLE;
        bool array = false;
    };
    std::vector<FBlock> blocks;
    std::vector<FTexture> textures;
    std::vector<FStorageBuffer> storageBuffers;
    std::vector<FStorageImage> storageImages;
};

namespace {
VKAPI_ATTR VkBool32 VKAPI_CALL ValidationCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT type, const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
    if ((severity & (VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)) &&
        (type & VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT)) {
        ++*static_cast<std::atomic<uint32_t>*>(user);
        std::cerr << "[Vulkan validation] " << data->pMessage << '\n';
    }
    return VK_FALSE;
}
bool HasLayer(const char* name) {
    uint32_t count = 0; vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count); vkEnumerateInstanceLayerProperties(&count, layers.data());
    for (const auto& layer : layers) if (std::strcmp(layer.layerName, name) == 0) return true;
    return false;
}
bool HasDeviceExtension(VkPhysicalDevice physical, const char* name) {
    uint32_t count = 0; vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> extensions(count);
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, extensions.data());
    for (const auto& ext : extensions) if (std::strcmp(ext.extensionName, name) == 0) return true;
    return false;
}
bool ChooseSurfaceFormat(VkPhysicalDevice physical, VkSurfaceKHR surface, VkSurfaceFormatKHR& chosen) {
    uint32_t count = 0;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr) != VK_SUCCESS || !count) return false;
    std::vector<VkSurfaceFormatKHR> formats(count);
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data()) != VK_SUCCESS || !count) return false;
    for (const auto preferred : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM})
        for (const auto& format : formats)
            if (format.format == preferred && format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { chosen = format; return true; }
    return false;
}
VkFormat LegacyCubeColorFormat(VkFormat swapchainFormat) {
    return swapchainFormat == VK_FORMAT_B8G8R8A8_UNORM ? VK_FORMAT_B8G8R8A8_SRGB : VK_FORMAT_R8G8B8A8_SRGB;
}
void DestroyBuffer(VkDevice device, FBufferHandles handles) {
    if (handles.buffer) vkDestroyBuffer(device, handles.buffer, nullptr);
    if (handles.memory) vkFreeMemory(device, handles.memory, nullptr);
}
bool CreateNativeBuffer(FBufferOwner& owner, VkDeviceSize bytes, VkBufferUsageFlags usage,
                        VkMemoryPropertyFlags properties, FBufferHandles& out) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = bytes; info.usage = usage; info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(owner.device, &info, nullptr, &out.buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements requirements{}; vkGetBufferMemoryRequirements(owner.device, out.buffer, &requirements);
    VkPhysicalDeviceMemoryProperties memory{}; vkGetPhysicalDeviceMemoryProperties(owner.physical, &memory);
    uint32_t type = memory.memoryTypeCount;
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if ((requirements.memoryTypeBits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & properties) == properties) { type = i; break; }
    if (type == memory.memoryTypeCount) { DestroyBuffer(owner.device, out); out = {}; return false; }
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = requirements.size; allocate.memoryTypeIndex = type;
    if (vkAllocateMemory(owner.device, &allocate, nullptr, &out.memory) != VK_SUCCESS ||
        vkBindBufferMemory(owner.device, out.buffer, out.memory, 0) != VK_SUCCESS) {
        DestroyBuffer(owner.device, out); out = {}; return false;
    }
    return true;
}
bool SubmitImmediate(VkDevice device, VkQueue queue, uint32_t family, const std::function<void(VkCommandBuffer)>& record, std::uint64_t& submissions) {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; poolInfo.queueFamilyIndex = family;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    if (vkCreateCommandPool(device, &poolInfo, nullptr, &pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = pool; allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocate.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    bool ok = vkAllocateCommandBuffers(device, &allocate, &command) == VK_SUCCESS;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (ok) ok = vkBeginCommandBuffer(command, &begin) == VK_SUCCESS;
    if (ok) { record(command); ok = vkEndCommandBuffer(command) == VK_SUCCESS; }
    if (ok) {
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount = 1; submit.pCommandBuffers = &command;
        ++submissions;
        ok = vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(queue) == VK_SUCCESS;
    }
    vkDestroyCommandPool(device, pool, nullptr); return ok;
}

}

FVulkanDevice::FVulkanDevice() : state_(std::make_unique<FState>()) {}
FVulkanDevice::~FVulkanDevice() { Shutdown(); }
std::unique_ptr<FRHICommandList> FVulkanDevice::CreateCommandList() { return std::make_unique<FVulkanCommandList>(*this); }
FRHIReadbackStats FVulkanDevice::ReadbackStats() const { auto stats=state_->readbackStats; stats.pending=state_->readbacks.size()+state_->backbufferReadbacks.size(); return stats; }
std::uint64_t FVulkanDevice::ContiguousCompletedPrefix(std::uint64_t completed,std::uint64_t submitted,const std::vector<std::uint64_t>& incomplete) {
    auto prefix=submitted;
    for(auto serial:incomplete) if(serial>completed && serial<=submitted) prefix=(std::min)(prefix,serial-1);
    return (std::max)(completed,prefix);
}
void FVulkanDevice::UpdateCompletedSerial(bool queueIdle) {
    auto& s=*state_; std::vector<std::uint64_t> incomplete;
    if(!queueIdle && s.device) {
        for(const auto& slot:s.slots) if(slot.serial>s.completedSerial && vkGetFenceStatus(s.device,slot.fence)!=VK_SUCCESS) incomplete.push_back(slot.serial);
        for(const auto& item:s.readbacks) if(item.fence && item.serial>s.completedSerial && vkGetFenceStatus(s.device,item.fence)!=VK_SUCCESS) incomplete.push_back(item.serial);
    }
    s.completedSerial=ContiguousCompletedPrefix(s.completedSerial,s.bufferOwner->submittedSerial,incomplete);
}
bool FVulkanDevice::RequestBackbufferReadback(FRHIReadbackCallback callback) {
    assert(IsInRenderingThread());
    auto& s=*state_; ++s.readbackStats.requests; s.backbufferReadbacks.push_back(std::move(callback)); return true;
}
bool FVulkanDevice::ReadbackTexture(FRHITexture& texture, FRHIReadbackCallback callback) {
    return ReadbackTextureMip(texture, 0, std::move(callback));
}
bool FVulkanDevice::ReadbackTextureMip(FRHITexture& texture, std::uint32_t mip, FRHIReadbackCallback callback) {
    ++state_->readbackStats.fullTextureRequests;
    const auto& desc = texture.Desc();
    return ReadbackTextureMipRegion(texture, mip, 0, 0,
        mip < 31 ? (std::max)(1, desc.width >> mip) : 1,
        mip < 31 ? (std::max)(1, desc.height >> mip) : 1, std::move(callback));
}
bool FVulkanDevice::ReadbackTextureRegion(FRHITexture& texture, int x, int y, int width, int height, FRHIReadbackCallback callback) {
    ++state_->readbackStats.regionRequests;
    return ReadbackTextureMipRegion(texture, 0, x, y, width, height, std::move(callback));
}
bool FVulkanDevice::ReadbackTextureMipRegion(FRHITexture& texture, std::uint32_t mip, int x, int y, int width, int height, FRHIReadbackCallback callback) {
    assert(IsInRenderingThread());
    auto& s=*state_; ++s.readbackStats.requests;
    FState::FReadback item; item.callback=std::move(callback);
    const auto& desc=texture.Desc(); item.result.width=desc.width; item.result.height=desc.height;
    item.result.layers=desc.cube ? 6u : (std::max)(1u,desc.arrayLayers); item.result.format=desc.format;
    auto fail=[&](const char* error) {
        item.result.error=error;
        if(item.staging.buffer) DestroyBuffer(s.device,item.staging);
        if(item.fence) vkDestroyFence(s.device,item.fence,nullptr);
        if(item.pool) vkDestroyCommandPool(s.device,item.pool,nullptr);
        item.staging={}; item.fence=VK_NULL_HANDLE; item.pool=VK_NULL_HANDLE;
        s.readbacks.push_back(std::move(item)); s.readbackStats.pending=s.readbacks.size(); return false;
    };
    auto* image=dynamic_cast<FVulkanTexture*>(&texture);
    if(!s.device || !image || !image->IsValidFor(s.bufferOwner) || image->layout==VK_IMAGE_LAYOUT_UNDEFINED)
        return fail("Vulkan readback requires an initialized texture");
    if (mip >= image->mipLevels) return fail("Vulkan readback mip out of range");
    const int mipWidth = (std::max)(1, desc.width >> mip), mipHeight = (std::max)(1, desc.height >> mip);
    if (x < 0 || y < 0 || width <= 0 || height <= 0 || x > mipWidth - width || y > mipHeight - height)
        return fail("Vulkan readback region out of range");
    item.result.width = width; item.result.height = height;
    const size_t stride=desc.format==ERHIPixelFormat::R8 ? 1 : desc.format==ERHIPixelFormat::RGBA32F ? 16 :
        desc.format==ERHIPixelFormat::RGB16F || desc.format==ERHIPixelFormat::RGBA16F || desc.format==ERHIPixelFormat::RG32UI ? 8 : 4;
    item.size=static_cast<size_t>(item.result.width)*item.result.height*item.result.layers*stride;
    if(!CreateNativeBuffer(*s.bufferOwner,item.size,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,item.staging))
        return fail("Vulkan readback staging allocation failed");
    ++s.readbackStats.stagingAllocations;
    VkCommandBuffer command=VK_NULL_HANDLE;
    auto* active=s.activeCommands;
    if(s.begun) {
        if(active && !active->SuspendForTransfer()) return fail("cannot suspend active pass for readback");
        command=s.slots[s.slot].command; item.serial=s.bufferOwner->submittedSerial+1;
    } else {
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pool.queueFamilyIndex=s.family; pool.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        if(vkCreateCommandPool(s.device,&pool,nullptr,&item.pool)!=VK_SUCCESS) return fail("Vulkan readback command pool failed");
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; alloc.commandPool=item.pool; alloc.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; alloc.commandBufferCount=1;
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if(vkAllocateCommandBuffers(s.device,&alloc,&command)!=VK_SUCCESS || vkCreateFence(s.device,&fence,nullptr,&item.fence)!=VK_SUCCESS)
            return fail("Vulkan readback submission setup failed");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if(vkBeginCommandBuffer(command,&begin)!=VK_SUCCESS) return fail("Vulkan readback command begin failed");
    }
    const VkImageAspectFlags aspect=desc.format==ERHIPixelFormat::Depth24 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    const auto previous=image->layout;
    TransitionImage(command,image->handles_.image,aspect,mip,1,previous,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,item.result.layers);
    VkBufferImageCopy copy{}; copy.imageSubresource={aspect,mip,0,item.result.layers};
    copy.imageOffset={x,y,0};
    copy.imageExtent={item.result.width,item.result.height,1};
    vkCmdCopyImageToBuffer(command,image->handles_.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,item.staging.buffer,1,&copy);
    TransitionImage(command,image->handles_.image,aspect,mip,1,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,previous,item.result.layers);
    if(s.begun) {
        if(active && !active->ResumeAfterTransfer()) {
            item.result.error="cannot resume active pass after readback";
            ++s.readbackStats.copies; s.readbacks.push_back(std::move(item));
            s.readbackStats.pending=s.readbacks.size(); return false;
        }
    } else {
        if(vkEndCommandBuffer(command)!=VK_SUCCESS) return fail("Vulkan readback command end failed");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount=1; submit.pCommandBuffers=&command;
        if(vkQueueSubmit(s.queue,1,&submit,item.fence)!=VK_SUCCESS) return fail("Vulkan readback queue submission failed");
        item.serial=++s.bufferOwner->submittedSerial; ++s.readbackStats.immediateSubmissions;
    }
    ++s.readbackStats.copies; s.readbacks.push_back(std::move(item)); s.readbackStats.pending=s.readbacks.size(); return true;
}
void FVulkanDevice::PumpReadbacks() {
    assert(IsInRenderingThread()); auto& s=*state_;
    if(s.readbacks.empty()) return;
    UpdateCompletedSerial();
    while(!s.readbacks.empty()) {
        auto& first=s.readbacks.front();
        if(first.staging.buffer) {
            if(first.serial>s.completedSerial) break;
        }
        auto item=std::move(first); s.readbacks.erase(s.readbacks.begin()); s.readbackStats.pending=s.readbacks.size();
        if(item.staging.buffer && item.result.error.empty()) {
            void* mapped=nullptr;
            if(vkMapMemory(s.device,item.staging.memory,0,item.size,0,&mapped)==VK_SUCCESS) {
                const auto* data=static_cast<const uint8_t*>(mapped); item.result.bytes.assign(data,data+item.size);
                vkUnmapMemory(s.device,item.staging.memory);
                if(item.result.format==ERHIPixelFormat::RGB8 || item.result.format==ERHIPixelFormat::RGB16F) {
                    const size_t component=item.result.format==ERHIPixelFormat::RGB8 ? 1 : 2;
                    const size_t pixels=static_cast<size_t>(item.result.width)*item.result.height*item.result.layers;
                    std::vector<uint8_t> packed(pixels*3*component);
                    for(size_t i=0;i<pixels;++i) std::memcpy(packed.data()+i*3*component,item.result.bytes.data()+i*4*component,3*component);
                    item.result.bytes=std::move(packed);
                }
                item.result.ok=true;
            } else item.result.error="Vulkan readback map failed";
        }
        if(item.staging.buffer) DestroyBuffer(s.device,item.staging);
        if(item.fence) vkDestroyFence(s.device,item.fence,nullptr);
        if(item.pool) vkDestroyCommandPool(s.device,item.pool,nullptr);
        if(item.result.ok) ++s.readbackStats.completed; else ++s.readbackStats.failed;
        if(item.callback) item.callback(std::move(item.result));
    }
}
void FVulkanDevice::FlushReadbacks() {
    assert(IsInRenderingThread()); auto& s=*state_; if(s.device && !s.begun) { vkQueueWaitIdle(s.queue); UpdateCompletedSerial(true); } PumpReadbacks();
}
glm::mat4 FVulkanDevice::ClipSpaceCorrection() const {
    glm::mat4 correction(1.0f);
    correction[0][0] = -1.0f; correction[1][1] = -1.0f;
    correction[2][2] = 0.5f; correction[3][2] = -0.5f; correction[3][3] = -1.0f;
    return correction;
}
bool FVulkanDevice::SupportsLinearFiltering(ERHIPixelFormat format) const {
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(state_->physical, VulkanTextureFormat(format), &properties);
    return (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
}
std::unique_ptr<FRHITexture> FVulkanDevice::CreateTexture(const FRHITextureDesc& desc) {
    auto& s = *state_;
    if (!s.device || desc.width <= 0 || desc.height <= 0 || (desc.cube && (desc.width != desc.height || desc.arrayLayers))) return nullptr;
    const VkFormat format = VulkanTextureFormat(desc.format);
    const bool depth = desc.format == ERHIPixelFormat::Depth24;
    uint32_t levels = 1;
    if (desc.generateMipmaps) for (int size = (std::max)(desc.width, desc.height); size > 1; size >>= 1) ++levels;
    if (desc.initialData && levels > 1) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(s.physical, format, &properties);
        constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_BLIT_SRC_BIT |
            VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((properties.optimalTilingFeatures & required) != required) return nullptr;
    }
    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (desc.shaderResource) usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (desc.renderTarget) usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (desc.depthStencil) usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (desc.storage) usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    FImageHandles image{};
    const VkImageAspectFlags aspect = depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    if (!CreateNativeImage(*s.bufferOwner, {static_cast<uint32_t>(desc.width), static_cast<uint32_t>(desc.height)}, format, usage, aspect, image, levels, desc.cube, desc.arrayLayers)) return nullptr;
    auto texture = std::make_unique<FVulkanTexture>(desc, s.bufferOwner, image, levels);
    s.bufferOwner->liveImages.push_back(image);
    UpdateTextureAnisotropy(*texture, desc.anisotropy);
    if (!desc.initialData) return texture;
    const size_t pixels = static_cast<size_t>(desc.width) * desc.height * (std::max)(1u,desc.arrayLayers);
    std::vector<uint8_t> converted;
    if (desc.format == ERHIPixelFormat::RGB8) {
        const auto* source = static_cast<const uint8_t*>(desc.initialData); converted.resize(pixels * 4);
        for (size_t i = 0; i < pixels; ++i) { std::memcpy(converted.data() + i * 4, source + i * 3, 3); converted[i * 4 + 3] = 255; }
    } else if (desc.format == ERHIPixelFormat::RGB16F || desc.format == ERHIPixelFormat::RGBA16F) {
        const auto* source = static_cast<const float*>(desc.initialData); const size_t channels = desc.format == ERHIPixelFormat::RGB16F ? 3 : 4;
        converted.resize(pixels * 8);
        for (size_t i = 0; i < pixels; ++i) for (size_t c = 0; c < 4; ++c) {
            const uint16_t value = glm::packHalf1x16(c < channels ? source[i * channels + c] : 1.0f);
            std::memcpy(converted.data() + (i * 4 + c) * 2, &value, 2);
        }
    } else {
        const size_t stride = desc.format == ERHIPixelFormat::R8 ? 1 : desc.format == ERHIPixelFormat::RGBA32F ? 16 : desc.format == ERHIPixelFormat::RG32UI ? 8 : 4;
        const auto* source = static_cast<const uint8_t*>(desc.initialData); converted.assign(source, source + pixels * stride);
    }
    if (desc.cube) { const auto face=converted; converted.reserve(face.size()*6); for (int i=1;i<6;++i) converted.insert(converted.end(),face.begin(),face.end()); }
    FBufferHandles staging{};
    if (!CreateNativeBuffer(*s.bufferOwner, converted.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging)) return nullptr;
    void* mapped = nullptr;
    if (vkMapMemory(s.device, staging.memory, 0, converted.size(), 0, &mapped) != VK_SUCCESS) { DestroyBuffer(s.device, staging); return nullptr; }
    std::memcpy(mapped, converted.data(), converted.size()); vkUnmapMemory(s.device, staging.memory);
    const uint32_t layers=desc.cube ? 6u : (std::max)(1u,desc.arrayLayers);
    const auto record = [&](VkCommandBuffer command) {
        TransitionImage(command, image.image, aspect, 0, levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,layers);
        VkBufferImageCopy copy{}; copy.imageSubresource = {aspect, 0, 0, layers}; copy.imageExtent = {static_cast<uint32_t>(desc.width), static_cast<uint32_t>(desc.height), 1};
        vkCmdCopyBufferToImage(command, staging.buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        int width = desc.width, height = desc.height;
        for (uint32_t level = 1; level < levels; ++level) {
            TransitionImage(command, image.image, aspect, level - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,layers);
            VkImageBlit blit{}; blit.srcSubresource = {aspect, level - 1, 0, layers}; blit.dstSubresource = {aspect, level, 0, layers};
            blit.srcOffsets[1] = {width, height, 1}; width = (std::max)(1, width / 2); height = (std::max)(1, height / 2); blit.dstOffsets[1] = {width, height, 1};
            vkCmdBlitImage(command, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
            TransitionImage(command, image.image, aspect, level - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,layers);
        }
        TransitionImage(command, image.image, aspect, levels - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,layers);
    };
    bool ok=false;
    if (s.begun) {
        auto* active=s.activeCommands;
        if (active && !active->SuspendForTransfer()) { DestroyBuffer(s.device,staging); return nullptr; }
        record(s.slots[s.slot].command); s.slots[s.slot].staged.push_back(staging);
        ok=!active || active->ResumeAfterTransfer();
    } else { ok=SubmitImmediate(s.device,s.queue,s.family,record,s.readbackStats.immediateSubmissions); DestroyBuffer(s.device,staging); }
    if (!ok) return nullptr;
    texture->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    return texture;
}
bool FVulkanDevice::UpdateR8Region(FRHITexture& texture, int x, int y, int w, int h, const uint8_t* data) {
    auto& s = *state_;
    auto* t = dynamic_cast<FVulkanTexture*>(&texture);
    const auto& d = texture.Desc();
    if (!s.begun || s.activeCommands || !t || !t->IsValidFor(s.bufferOwner) || !data ||
        d.format != ERHIPixelFormat::R8 || d.cube || d.arrayLayers || d.generateMipmaps ||
        x < 0 || y < 0 || w <= 0 || h <= 0 || x > d.width - w || y > d.height - h) return false;
    auto& slot = s.slots[s.slot];
    VkBuffer buffer{};
    VkBufferImageCopy copy{};
    if (!slot.Stage(*s.bufferOwner, data, VkDeviceSize(w) * h, buffer, copy.bufferOffset)) return false;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {x, y, 0};
    copy.imageExtent = {uint32_t(w), uint32_t(h), 1};
    TransitionImage(slot.command, t->handles_.image, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1,
                    t->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(slot.command, buffer, t->handles_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    TransitionImage(slot.command, t->handles_.image, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, t->layout);
    return true;
}
bool FVulkanDevice::UpdateTextureAnisotropy(FRHITexture& texture, float requested) {
    auto* native = dynamic_cast<FVulkanTexture*>(&texture);
    if (!native || !native->IsValidFor(state_->bufferOwner)) return false;
    bool supported; float maximum; TextureAnisotropyLimit(supported, maximum);
    native->anisotropy = (std::max)(1.0f, (std::min)(requested, maximum)); return true;
}
bool FVulkanDevice::DrainErrors() {
    const auto current = state_->validationMessages.load();
    const bool clean = current == state_->lastDrainedMessages;
    state_->lastDrainedMessages = current; return clean;
}
bool FVulkanDevice::SupportsTessellation() const { return state_->tessellation; }
void FVulkanDevice::GeometryLimits(int& uniforms, int& textures) const {
    if (!state_->physical) { uniforms = textures = 0; return; }
    VkPhysicalDeviceProperties properties{}; vkGetPhysicalDeviceProperties(state_->physical, &properties);
    uniforms = static_cast<int>((std::min)(properties.limits.maxUniformBufferRange / 4u, static_cast<uint32_t>((std::numeric_limits<int>::max)())));
    textures = static_cast<int>((std::min)(properties.limits.maxPerStageDescriptorSamplers, static_cast<uint32_t>((std::numeric_limits<int>::max)())));
}
std::uint64_t FVulkanDevice::ContextGeneration() const { return state_->generation; }
FGlobalShaderMap* FVulkanDevice::GlobalShaderMap() { return &state_->shaderMap; }
bool FVulkanDevice::BuildShaderParameterLayout(FRHIGraphicsPipeline& pipeline, const std::vector<FShaderParameterField>& fields, FShaderParameterLayout& layout, std::string& error) {
    auto* native = dynamic_cast<FVulkanGraphicsPipeline*>(&pipeline);
    if (!native) { error = "invalid Vulkan pipeline"; return false; }
    FShaderParameterLayout result;
    std::vector<std::vector<FVulkanGraphicsPipeline::FParameterDestination>> destinations;
    for (const auto& field : fields) {
        std::vector<FVulkanGraphicsPipeline::FParameterDestination> matches;
        auto matchMember = [&](const FVulkanBlockMember& member, bool push) {
            if (member.name != field.name) return true;
            bool compatible = member.parameterType == static_cast<int>(field.type);
            size_t needed = 4;
            switch (field.type) {
            case EShaderParameterType::Vec2: case EShaderParameterType::IVec2: needed = 8; break;
            case EShaderParameterType::Vec3: needed = 12; break;
            case EShaderParameterType::Vec4: needed = 16; break;
            case EShaderParameterType::Mat3: needed = 44; compatible = compatible && member.matrixStride == 16; break;
            case EShaderParameterType::Mat4: needed = 64; compatible = compatible && member.matrixStride == 16; break;
            case EShaderParameterType::Vec3Array:
                compatible = compatible && field.count > 0 && field.count == member.arrayCount && member.arrayStride >= sizeof(glm::vec3);
                needed = compatible ? static_cast<size_t>(field.count - 1) * member.arrayStride + sizeof(glm::vec3) : 0;
                break;
            default: break;
            }
            if (!compatible || needed > member.size) { error = std::string("SPIR-V parameter type or size mismatch: ") + field.name; return false; }
            matches.push_back({member.set, member.binding, member.offset, member.size, member.arrayStride, false, push});
            return true;
        };
        for (const auto& member : native->reflection.blockMembers) if (!matchMember(member, false)) return false;
        for (const auto& member : native->reflection.pushConstants) if (!matchMember(member, true)) return false;
        for (const auto& binding : native->reflection.bindings) if (binding.name == field.name && binding.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
            matches.push_back({binding.set, binding.binding, 0, 0, 0, true});
        if (matches.empty()) {
            // The lighting identity sampler is declared for the shared G-buffer
            // interface but never read, so shader optimization can remove it.
            if (std::strcmp(field.name, "uIdentity") == 0 && field.type == EShaderParameterType::Texture) {
                static std::atomic<bool> warned{false};
                if (!warned.exchange(true)) std::cerr << "[Vulkan] inactive shader parameter uIdentity ignored\n";
                continue;
            }
            error = std::string("SPIR-V parameter missing: ") + field.name; return false;
        }
        for (const auto& match : matches) if (match.sampler != (field.type == EShaderParameterType::Texture)) {
            error = std::string("SPIR-V parameter type mismatch: ") + field.name; return false;
        }
        result.bindings.push_back({field.offset, field.type, static_cast<int>(destinations.size()), 0, field.count});
        destinations.push_back(std::move(matches));
    }
    *native->destinations = std::move(destinations); layout = std::move(result); error.clear(); return true;
}
bool FVulkanDevice::IsContextActive() const { return state_->device != VK_NULL_HANDLE; }
void FVulkanDevice::TextureAnisotropyLimit(bool& supported, float& maximum) const {
    supported = false; maximum = 1.0f;
    if (!state_->physical) return;
    VkPhysicalDeviceFeatures features{}; vkGetPhysicalDeviceFeatures(state_->physical, &features);
    VkPhysicalDeviceProperties properties{}; vkGetPhysicalDeviceProperties(state_->physical, &properties);
    supported = features.samplerAnisotropy == VK_TRUE;
    if (supported) maximum = properties.limits.maxSamplerAnisotropy;
}
void FVulkanDevice::RenderTargetLimits(int& attachments, int& drawBuffers, int& textureSize) const {
    attachments = drawBuffers = textureSize = 0;
    if (!state_->physical) return;
    VkPhysicalDeviceProperties properties{}; vkGetPhysicalDeviceProperties(state_->physical, &properties);
    const auto clamp = [](uint32_t value) { return static_cast<int>((std::min)(value, static_cast<uint32_t>((std::numeric_limits<int>::max)()))); };
    attachments = drawBuffers = clamp(properties.limits.maxColorAttachments);
    textureSize = clamp(properties.limits.maxImageDimension2D);
}
std::unique_ptr<FRHIBuffer> FVulkanDevice::CreateBuffer(ERHIBufferUsage usage, const void* data, std::size_t bytes) {
    auto& s = *state_; if (!s.device || !bytes) return nullptr;
    VkBufferUsageFlags flags = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    flags |= usage == ERHIBufferUsage::Storage ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT : usage == ERHIBufferUsage::Index ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT : VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    FBufferHandles destination{};
    if (!CreateNativeBuffer(*s.bufferOwner, bytes, flags, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, destination)) return nullptr;
    auto result = std::make_unique<FVulkanBuffer>(bytes, usage, s.bufferOwner, destination);
    s.bufferOwner->live.push_back(destination);
    if (data && !UpdateBuffer(*result, data, bytes)) return nullptr;
    return result;
}
bool FVulkanDevice::UpdateBuffer(FRHIBuffer& buffer, const void* data, std::size_t bytes) {
    auto& s = *state_; auto* native = dynamic_cast<FVulkanBuffer*>(&buffer);
    if (!s.device || !native || !native->IsValidFor(s.bufferOwner) || !data || !bytes) return false;
    if (bytes > native->Capacity()) {
        VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | (native->Usage() == ERHIBufferUsage::Storage ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT : native->Usage() == ERHIBufferUsage::Index ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT : VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        FBufferHandles replacement{};
        if (!CreateNativeBuffer(*s.bufferOwner, bytes, usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, replacement)) return false;
        native->Replace(replacement, bytes);
    }
    FBufferHandles staging{};
    VkDeviceSize sourceOffset = 0;
    if (s.begun && native->Usage() == ERHIBufferUsage::Instance) {
        if (!s.slots[s.slot].Stage(*s.bufferOwner, data, bytes, staging.buffer, sourceOffset)) return false;
    } else {
        if (!CreateNativeBuffer(*s.bufferOwner, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging)) return false;
        void* mapped = nullptr;
        if (vkMapMemory(s.device, staging.memory, 0, bytes, 0, &mapped) != VK_SUCCESS) { DestroyBuffer(s.device, staging); return false; }
        std::memcpy(mapped, data, bytes); vkUnmapMemory(s.device, staging.memory);
    }
    native->SetSize(bytes);
    if (s.begun) {
        auto* active = s.activeCommands;
        if (active && !active->SuspendForTransfer()) { if (staging.memory) DestroyBuffer(s.device, staging); return false; }
        auto& slot = s.slots[s.slot];
        VkBufferMemoryBarrier2 before{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
        before.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT; before.srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
        before.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; before.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        before.srcQueueFamilyIndex = before.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; before.buffer = native->Handle(); before.size = bytes;
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dependency.bufferMemoryBarrierCount = 1; dependency.pBufferMemoryBarriers = &before;
        vkCmdPipelineBarrier2(slot.command, &dependency);
        VkBufferCopy copy{sourceOffset, 0, static_cast<VkDeviceSize>(bytes)}; vkCmdCopyBuffer(slot.command, staging.buffer, native->Handle(), 1, &copy);
        VkBufferMemoryBarrier2 after = before; after.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; after.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        after.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        after.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        dependency.pBufferMemoryBarriers = &after; vkCmdPipelineBarrier2(slot.command, &dependency);
        if (staging.memory) slot.staged.push_back(staging);
        return !active || active->ResumeAfterTransfer();
    }
    s.pendingUploads.push_back({staging, native->Handle(), static_cast<VkDeviceSize>(bytes)});
    ++s.bufferOwner->pendingUploads; return true;
}
bool FVulkanDevice::UpdateBufferRange(FRHIBuffer& buffer, std::size_t offset, const void* data, std::size_t bytes) {
    auto& s=*state_; auto* native=dynamic_cast<FVulkanBuffer*>(&buffer);
    if(!s.device || !native || !native->IsValidFor(s.bufferOwner) || !data || !bytes ||
       offset>native->Size() || bytes>native->Size()-offset) return false;
    FBufferHandles staging{};
    if(!CreateNativeBuffer(*s.bufferOwner,bytes,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,staging)) return false;
    void* mapped=nullptr;
    if(vkMapMemory(s.device,staging.memory,0,bytes,0,&mapped)!=VK_SUCCESS) { DestroyBuffer(s.device,staging); return false; }
    std::memcpy(mapped,data,bytes); vkUnmapMemory(s.device,staging.memory);
    if(s.begun) {
        auto* active=s.activeCommands;
        if(active && !active->SuspendForTransfer()) { DestroyBuffer(s.device,staging); return false; }
        auto& slot=s.slots[s.slot];
        VkBufferMemoryBarrier2 before{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
        before.srcStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT; before.srcAccessMask=VK_ACCESS_2_MEMORY_READ_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT;
        before.dstStageMask=VK_PIPELINE_STAGE_2_TRANSFER_BIT; before.dstAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT;
        before.srcQueueFamilyIndex=before.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        before.buffer=native->Handle(); before.offset=offset; before.size=bytes;
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dependency.bufferMemoryBarrierCount=1; dependency.pBufferMemoryBarriers=&before;
        vkCmdPipelineBarrier2(slot.command,&dependency);
        VkBufferCopy copy{0,static_cast<VkDeviceSize>(offset),static_cast<VkDeviceSize>(bytes)};
        vkCmdCopyBuffer(slot.command,staging.buffer,native->Handle(),1,&copy);
        VkBufferMemoryBarrier2 after=before; after.srcStageMask=VK_PIPELINE_STAGE_2_TRANSFER_BIT; after.srcAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT;
        after.dstStageMask=VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT|VK_PIPELINE_STAGE_2_TRANSFER_BIT|VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        after.dstAccessMask=VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_2_INDEX_READ_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT|VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        dependency.pBufferMemoryBarriers=&after; vkCmdPipelineBarrier2(slot.command,&dependency); slot.staged.push_back(staging);
        return !active || active->ResumeAfterTransfer();
    }
    s.pendingUploads.push_back({staging,native->Handle(),static_cast<VkDeviceSize>(bytes),static_cast<VkDeviceSize>(offset)});
    ++s.bufferOwner->pendingUploads; return true;
}
FRHIShader* FVulkanDevice::GetOrCreateComputeShader(const char* name, std::uint32_t permutation, std::string& error) {
    auto& s=*state_;
    if (!s.device || !name || !*name) { error="Vulkan compute shader requires an initialized device and name"; return nullptr; }
    const auto key=std::string(name)+":"+std::to_string(permutation);
    const auto found=s.computePipelines.find(key);
    if (found!=s.computePipelines.end()) { error.clear(); return found->second.get(); }
    FVulkanShaderModuleSet shader;
    if (!LoadVulkanComputeShader(name,permutation,shader,error)) return nullptr;
    auto result=std::make_unique<FVulkanComputeShader>(); result->device=s.device; result->reflection=shader.reflection;
    // Stage-specific descriptor sets 0..2 remain empty; compute occupies set 3.
    for (uint32_t set=0;set<4;++set) {
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        for (const auto& b:shader.reflection.bindings) if (b.set==set) {
            VkDescriptorSetLayoutBinding item{}; item.binding=b.binding; item.descriptorType=static_cast<VkDescriptorType>(b.descriptorType);
            item.descriptorCount=b.count; item.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT; bindings.push_back(item);
        }
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount=static_cast<uint32_t>(bindings.size()); info.pBindings=bindings.data();
        VkDescriptorSetLayout layout=VK_NULL_HANDLE;
        if (vkCreateDescriptorSetLayout(s.device,&info,nullptr,&layout)!=VK_SUCCESS) { error="Vulkan compute descriptor layout creation failed"; return nullptr; }
        result->descriptorLayouts.push_back(layout);
    }
    VkPushConstantRange range{}; range.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT; range.size=shader.reflection.pushConstantSize;
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount=static_cast<uint32_t>(result->descriptorLayouts.size()); layout.pSetLayouts=result->descriptorLayouts.data();
    layout.pushConstantRangeCount=range.size ? 1u : 0u; layout.pPushConstantRanges=range.size ? &range : nullptr;
    if (vkCreatePipelineLayout(s.device,&layout,nullptr,&result->layout)!=VK_SUCCESS) { error="Vulkan compute pipeline layout creation failed"; return nullptr; }
    VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    moduleInfo.codeSize=shader.computeWords.size()*sizeof(uint32_t); moduleInfo.pCode=shader.computeWords.data();
    VkShaderModule module=VK_NULL_HANDLE;
    if (vkCreateShaderModule(s.device,&moduleInfo,nullptr,&module)!=VK_SUCCESS) { error="Vulkan compute shader module creation failed"; return nullptr; }
    VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipeline.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; pipeline.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline.stage.module=module; pipeline.stage.pName="main"; pipeline.layout=result->layout;
    const auto status=vkCreateComputePipelines(s.device,s.pipelineCache,1,&pipeline,nullptr,&result->pipeline);
    vkDestroyShaderModule(s.device,module,nullptr);
    if (status!=VK_SUCCESS) { error="Vulkan compute pipeline creation failed"; return nullptr; }
    auto* output=result.get(); s.computePipelines.emplace(key,std::move(result)); error.clear(); return output;
}
FRHIGraphicsPipeline* FVulkanDevice::GetOrCreatePipeline(const FRHIGraphicsPipelineDesc& desc, std::string& error) {
    auto& s = *state_;
    if (!s.device || !desc.shaderName || !*desc.shaderName) { error = "Vulkan pipeline requires shaderName and an initialized device"; return nullptr; }
    std::ostringstream key;
    const bool patches = desc.patchControlPoints != 0;
    if (patches != bool(desc.tessControlSource) || patches != bool(desc.tessEvaluationSource) ||
        (patches && !s.tessellation)) { error = "invalid Vulkan patch pipeline"; return nullptr; }
    key << desc.patchControlPoints << ':' << desc.shaderName << ':' << desc.permutationId << ':' << desc.vertexLayout.stride << ':' << desc.instanceLayout.stride
        << ':' << desc.depthTest << ':' << desc.depthWrite << ':' << static_cast<int>(desc.blendMode) << ':' << static_cast<int>(desc.depthCompare)
        << ':' << static_cast<int>(desc.depthFormat) << ':' << static_cast<int>(desc.polygonMode) << ':' << static_cast<int>(desc.frontFace);
    for (const auto& a : desc.vertexLayout.attributes)
        key << ':' << a.location << ',' << a.components << ',' << static_cast<int>(a.type) << ',' << a.normalized << ',' << a.offset << ',' << a.divisor << ',' << a.integer;
    key << '|';
    for (const auto& a : desc.instanceLayout.attributes)
        key << ':' << a.location << ',' << a.components << ',' << static_cast<int>(a.type) << ',' << a.normalized << ',' << a.offset << ',' << a.divisor << ',' << a.integer;
    for (auto format : desc.colorFormats) key << ':' << static_cast<int>(format);
    for (auto mask : desc.colorWriteMask) key << ':' << static_cast<int>(mask);
    const auto found = s.pipelines.find(key.str()); if (found != s.pipelines.end()) { error.clear(); return found->second.get(); }
    FVulkanShaderModuleSet shader;
    if (!LoadVulkanShader(desc.shaderName, desc.permutationId, shader, error)) return nullptr;
    if (patches != !shader.tessControlWords.empty() || patches != !shader.tessEvaluationWords.empty() ||
        (desc.geometrySource && shader.geometryWords.empty()) || (desc.fragmentSource && shader.fragmentWords.empty())) {
        error = std::string("SPIR-V missing required shader stage: ") + desc.shaderName; return nullptr;
    }
    VkShaderModule stages[5]{};
    auto makeModule = [&](const std::vector<uint32_t>& words, VkShaderModule& module) {
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = words.size() * sizeof(uint32_t); info.pCode = words.data();
        return vkCreateShaderModule(s.device, &info, nullptr, &module) == VK_SUCCESS;
    };
    if (!makeModule(shader.vertexWords, stages[0]) ||
        (!shader.fragmentWords.empty() && !makeModule(shader.fragmentWords, stages[1])) ||
        (!shader.geometryWords.empty() && !makeModule(shader.geometryWords, stages[2])) ||
        (patches && (!makeModule(shader.tessControlWords, stages[3]) ||
                     !makeModule(shader.tessEvaluationWords, stages[4])))) {
        for (auto module : stages) if (module) vkDestroyShaderModule(s.device, module, nullptr);
        error = "Vulkan shader module creation failed"; return nullptr;
    }
    auto pipeline = std::make_unique<FVulkanGraphicsPipeline>(); pipeline->device = s.device; pipeline->reflection = shader.reflection;
    pipeline->cullMode = desc.cullMode;
    const std::string shaderKey = std::string(desc.shaderName) + ':' + std::to_string(desc.permutationId);
    auto& destinations = s.parameterDestinations[shaderKey];
    if (!destinations) destinations = std::make_shared<FVulkanGraphicsPipeline::FDestinations>();
    pipeline->destinations = destinations;
    uint32_t setCount = 0;
    for (const auto& binding : shader.reflection.bindings) setCount = (std::max)(setCount, binding.set + 1);
    for (uint32_t set = 0; set < setCount; ++set) {
        std::vector<VkDescriptorSetLayoutBinding> setBindings;
        for (const auto& binding : shader.reflection.bindings) if (binding.set == set) {
            VkDescriptorSetLayoutBinding item{}; item.binding = binding.binding;
            item.descriptorType = static_cast<VkDescriptorType>(binding.descriptorType); item.descriptorCount = binding.count;
            item.stageFlags = set == 0 ? VK_SHADER_STAGE_VERTEX_BIT : set == 1 ? VK_SHADER_STAGE_FRAGMENT_BIT :
                              set == 2 ? VK_SHADER_STAGE_GEOMETRY_BIT :
                              binding.binding % 2 ? VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT :
                                                    VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;
            setBindings.push_back(item);
        }
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = static_cast<uint32_t>(setBindings.size()); setInfo.pBindings = setBindings.data();
        VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
        if (vkCreateDescriptorSetLayout(s.device, &setInfo, nullptr, &setLayout) != VK_SUCCESS) {
            for (auto module : stages) if (module) vkDestroyShaderModule(s.device, module, nullptr);
            error = "Vulkan descriptor set layout creation failed"; return nullptr;
        }
        pipeline->descriptorLayouts.push_back(setLayout);
    }
    VkPushConstantRange push{}; push.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    push.size = shader.reflection.pushConstantSize;
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.pushConstantRangeCount = push.size ? 1u : 0u; layout.pPushConstantRanges = push.size ? &push : nullptr;
    layout.setLayoutCount = static_cast<uint32_t>(pipeline->descriptorLayouts.size()); layout.pSetLayouts = pipeline->descriptorLayouts.data();
    if (vkCreatePipelineLayout(s.device, &layout, nullptr, &pipeline->layout) != VK_SUCCESS) {
        for (auto module : stages) if (module) vkDestroyShaderModule(s.device, module, nullptr);
        error = "Vulkan pipeline layout creation failed"; return nullptr;
    }
    std::vector<VkPipelineShaderStageCreateInfo> stageInfo;
    const VkShaderStageFlagBits stageKinds[] = {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT, VK_SHADER_STAGE_GEOMETRY_BIT,
        VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT};
    for (int i = 0; i < 5; ++i) if (stages[i]) {
        VkPipelineShaderStageCreateInfo item{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        item.module = stages[i]; item.pName = "main"; item.stage = stageKinds[i]; stageInfo.push_back(item);
    }
    std::vector<VkVertexInputBindingDescription> bindings;
    std::vector<VkVertexInputAttributeDescription> attributes;
    auto appendLayout = [&](const FRHIVertexLayout& input, uint32_t binding, VkVertexInputRate rate) {
        if (input.attributes.empty()) return true;
        bindings.push_back({binding, static_cast<uint32_t>(input.stride), rate});
        for (const auto& a : input.attributes) {
            VkFormat format = VK_FORMAT_UNDEFINED;
            if (a.type == ERHIAttributeType::Float && a.components >= 1 && a.components <= 4) {
                static const VkFormat formats[] = {VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT};
                format = formats[a.components - 1];
            }
            if (a.type == ERHIAttributeType::UnsignedInt && a.components >= 1 && a.components <= 4) {
                static const VkFormat formats[] = {VK_FORMAT_R32_UINT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32A32_UINT};
                format = formats[a.components - 1];
            }
            if (format == VK_FORMAT_UNDEFINED || a.divisor > 1) return false;
            attributes.push_back({a.location, binding, format, static_cast<uint32_t>(a.offset)});
        }
        return true;
    };
    if (!appendLayout(desc.vertexLayout, 0, VK_VERTEX_INPUT_RATE_VERTEX) || !appendLayout(desc.instanceLayout, 1, VK_VERTEX_INPUT_RATE_INSTANCE)) {
        for (auto module : stages) if (module) vkDestroyShaderModule(s.device, module, nullptr);
        error = "unsupported Vulkan vertex attribute"; return nullptr;
    }
    VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertex.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size()); vertex.pVertexBindingDescriptions = bindings.data();
    vertex.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size()); vertex.pVertexAttributeDescriptions = attributes.data();
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = patches ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineTessellationStateCreateInfo tess{VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO};
    tess.patchControlPoints = desc.patchControlPoints;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = desc.polygonMode == ERHIPolygonMode::Fill ? VK_POLYGON_MODE_FILL : VK_POLYGON_MODE_LINE;
    raster.cullMode = VK_CULL_MODE_NONE; raster.frontFace = desc.frontFace == ERHIFrontFace::CCW ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE; raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = desc.depthTest; depth.depthWriteEnable = desc.depthWrite;
    depth.depthCompareOp = desc.depthCompare == ERHIDepthCompare::Equal ? VK_COMPARE_OP_EQUAL : desc.depthCompare == ERHIDepthCompare::Always ? VK_COMPARE_OP_ALWAYS : VK_COMPARE_OP_LESS;
    std::vector<VkPipelineColorBlendAttachmentState> blend(desc.colorFormats.size());
    std::vector<VkFormat> colorFormats;
    for (size_t i = 0; i < blend.size(); ++i) {
        blend[i].blendEnable = desc.blendMode != ERHIBlendMode::None;
        const bool additive = desc.blendMode == ERHIBlendMode::Additive;
        const bool optical = desc.blendMode == ERHIBlendMode::Optical;
        const bool premultiplied = desc.blendMode == ERHIBlendMode::PremultipliedAlpha;
        blend[i].srcColorBlendFactor = additive || optical || premultiplied ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
        blend[i].dstColorBlendFactor = optical ? VK_BLEND_FACTOR_SRC_ALPHA :
            (additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        blend[i].colorBlendOp = VK_BLEND_OP_ADD;
        blend[i].srcAlphaBlendFactor = optical ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE;
        blend[i].dstAlphaBlendFactor = additive || optical ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend[i].alphaBlendOp = VK_BLEND_OP_ADD;
        blend[i].colorWriteMask = desc.colorWriteMask[i];
        // The V2 cube writes linear color into its sRGB offscreen target.
        colorFormats.push_back(std::strcmp(desc.shaderName, "TestCube") == 0 ? LegacyCubeColorFormat(s.format) : VulkanTextureFormat(desc.colorFormats[i]));
    }
    VkPipelineColorBlendStateCreateInfo color{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; color.attachmentCount = static_cast<uint32_t>(blend.size()); color.pAttachments = blend.data();
    const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dynamic.dynamicStateCount = 3; dynamic.pDynamicStates = dynamicStates;
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = static_cast<uint32_t>(colorFormats.size()); rendering.pColorAttachmentFormats = colorFormats.data();
    rendering.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; info.pNext = &rendering;
    info.stageCount = static_cast<uint32_t>(stageInfo.size()); info.pStages = stageInfo.data(); info.pVertexInputState = &vertex; info.pInputAssemblyState = &assembly;
    info.pTessellationState = patches ? &tess : nullptr;
    info.pViewportState = &viewport; info.pRasterizationState = &raster; info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth; info.pColorBlendState = &color; info.pDynamicState = &dynamic; info.layout = pipeline->layout;
    VkResult result = vkCreateGraphicsPipelines(s.device, s.pipelineCache, 1, &info, nullptr, &pipeline->pipeline);
    for (auto module : stages) if (module) vkDestroyShaderModule(s.device, module, nullptr);
    if (result != VK_SUCCESS) { error = "Vulkan graphics pipeline creation failed"; return nullptr; }
    auto* output = pipeline.get(); s.pipelines.emplace(key.str(), std::move(pipeline)); error.clear(); return output;
}
EVulkanInitResult FVulkanDevice::Initialize(GLFWwindow* window, bool enableValidation, std::string& error) {
    auto& s = *state_; s.window = window;
    uint32_t extensionCount = 0;
    const char** required = glfwGetRequiredInstanceExtensions(&extensionCount);
    if (!required) { error = "GLFW supplied no Vulkan extensions"; return EVulkanInitResult::Unavailable; }
    std::vector<const char*> extensions(required, required + extensionCount);
    const bool validation = enableValidation && HasLayer("VK_LAYER_KHRONOS_validation");
    if (validation) std::cout << "[Vulkan] validation layer enabled\n";
    if (validation) extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    else if (enableValidation) std::cout << "[Vulkan] validation layer unavailable\n";
    const char* layer = "VK_LAYER_KHRONOS_validation";
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.pApplicationName = "Engine"; app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; create.pApplicationInfo = &app;
    create.enabledExtensionCount = static_cast<uint32_t>(extensions.size()); create.ppEnabledExtensionNames = extensions.data();
    create.enabledLayerCount = validation ? 1u : 0u; create.ppEnabledLayerNames = validation ? &layer : nullptr;
    const VkResult instanceResult = vkCreateInstance(&create, nullptr, &s.instance);
    if (instanceResult != VK_SUCCESS) {
        if (instanceResult == VK_ERROR_INCOMPATIBLE_DRIVER) error = "Vulkan driver unavailable";
        else if (instanceResult == VK_ERROR_EXTENSION_NOT_PRESENT) error = "required Vulkan instance extension unavailable";
        else error = "vkCreateInstance failed";
        return instanceResult == VK_ERROR_INCOMPATIBLE_DRIVER || instanceResult == VK_ERROR_EXTENSION_NOT_PRESENT
            ? EVulkanInitResult::Unavailable : EVulkanInitResult::Failed;
    }
    volkLoadInstance(s.instance);
    if (validation) {
        VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        debug.pfnUserCallback = ValidationCallback; debug.pUserData = &s.validationMessages;
        if (vkCreateDebugUtilsMessengerEXT(s.instance, &debug, nullptr, &s.messenger) != VK_SUCCESS) { error = "debug messenger creation failed"; return EVulkanInitResult::Failed; }
    }
    if (glfwCreateWindowSurface(s.instance, window, nullptr, &s.surface) != VK_SUCCESS) { error = "window surface creation failed"; return EVulkanInitResult::Failed; }
    uint32_t physicalCount = 0;
    if (vkEnumeratePhysicalDevices(s.instance, &physicalCount, nullptr) != VK_SUCCESS) { error = "Vulkan physical device enumeration failed"; return EVulkanInitResult::Failed; }
    if (!physicalCount) { error = "no Vulkan physical devices"; return EVulkanInitResult::Unavailable; }
    std::vector<VkPhysicalDevice> physicals(physicalCount);
    if (vkEnumeratePhysicalDevices(s.instance, &physicalCount, physicals.data()) != VK_SUCCESS) { error = "Vulkan physical device enumeration failed"; return EVulkanInitResult::Failed; }
    auto* overrideVar = FConsoleManager::Get().FindConsoleVariable("r.Vulkan.Device");
    const std::string overrideName = overrideVar ? overrideVar->GetString() : "";
    int bestScore = -1; bool requestedDeviceFound = false;
    for (VkPhysicalDevice physical : physicals) {
        VkPhysicalDeviceProperties props{}; vkGetPhysicalDeviceProperties(physical, &props);
        if (!overrideName.empty() && std::string(props.deviceName).find(overrideName) != std::string::npos) requestedDeviceFound = true;
        if (overrideName.empty() && props.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU &&
            props.deviceType != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) continue;
        if (props.apiVersion < VK_API_VERSION_1_3 || (!overrideName.empty() && std::string(props.deviceName).find(overrideName) == std::string::npos) ||
            !HasDeviceExtension(physical, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;
        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; features.pNext = &f13;
        vkGetPhysicalDeviceFeatures2(physical, &features);
        if (!f13.dynamicRendering || !f13.synchronization2 || !features.features.geometryShader) continue;
        uint32_t count = 0; vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count); vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
        for (uint32_t i = 0; i < count; ++i) {
            VkBool32 present = VK_FALSE; vkGetPhysicalDeviceSurfaceSupportKHR(physical, i, s.surface, &present);
            if (!(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !present) continue;
            const int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 1;
            if (score > bestScore) { s.physical = physical; s.family = i; bestScore = score; }
            break;
        }
    }
    if (!s.physical) {
        const bool missing = !overrideName.empty() && !requestedDeviceFound;
        error = missing ? "requested Vulkan device not found" : "no Vulkan 1.3 graphics/present device matching requirements";
        return missing ? EVulkanInitResult::RequestedDeviceNotFound : EVulkanInitResult::Failed;
    }
    VkSurfaceFormatKHR initialFormat{};
    if (!ChooseSurfaceFormat(s.physical, s.surface, initialFormat)) { error = "Vulkan surface format unavailable"; return EVulkanInitResult::Failed; }
    s.format = initialFormat.format;
    VkPhysicalDeviceProperties props{}; vkGetPhysicalDeviceProperties(s.physical, &props);
    s.uniformAlignment = (std::max)(VkDeviceSize(1), props.limits.minUniformBufferOffsetAlignment);
    {
        std::ostringstream path;
        path << "Saved/VulkanPipelineCache-" << std::hex << props.vendorID << '-' << props.deviceID << '-';
        for (auto byte : props.pipelineCacheUUID) path << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte);
        s.pipelineCachePath = path.str() + ".bin";
    }
    std::cout << "[Vulkan] device=" << props.deviceName << " api=" << VK_VERSION_MAJOR(props.apiVersion) << '.'
              << VK_VERSION_MINOR(props.apiVersion) << '.' << VK_VERSION_PATCH(props.apiVersion)
              << " driver=" << props.driverVersion << " queue=" << s.family << '\n';
    float priority = 1.0f; VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueFamilyIndex = s.family; queue.queueCount = 1; queue.pQueuePriorities = &priority;
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.dynamicRendering = VK_TRUE; f13.synchronization2 = VK_TRUE;
    const char* swapchainExt = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; dc.pNext = &f13; dc.queueCreateInfoCount = 1; dc.pQueueCreateInfos = &queue;
    VkPhysicalDeviceFeatures supported{}; vkGetPhysicalDeviceFeatures(s.physical, &supported);
    VkPhysicalDeviceFeatures enabled{}; enabled.geometryShader = VK_TRUE; enabled.samplerAnisotropy = supported.samplerAnisotropy;
    enabled.tessellationShader = supported.tessellationShader;
    s.tessellation = enabled.tessellationShader == VK_TRUE;
    dc.pEnabledFeatures = &enabled;
    dc.enabledExtensionCount = 1; dc.ppEnabledExtensionNames = &swapchainExt;
    if (vkCreateDevice(s.physical, &dc, nullptr, &s.device) != VK_SUCCESS) { error = "vkCreateDevice failed"; return EVulkanInitResult::Failed; }
    volkLoadDevice(s.device); vkGetDeviceQueue(s.device, s.family, 0, &s.queue);
    s.bufferOwner->device = s.device; s.bufferOwner->physical = s.physical;
    static std::atomic<uint64_t> nextGeneration{0}; s.generation = ++nextGeneration; s.bufferOwner->generation = s.generation;
    std::vector<char> savedCache;
    { std::ifstream in(s.pipelineCachePath, std::ios::binary | std::ios::ate);
      if (in) { auto size = in.tellg(); if (size > 0) { savedCache.resize(static_cast<size_t>(size)); in.seekg(0); in.read(savedCache.data(), size); } } }
    VkPipelineCacheCreateInfo cache{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    cache.initialDataSize = savedCache.size(); cache.pInitialData = savedCache.empty() ? nullptr : savedCache.data();
    VkResult cacheResult = vkCreatePipelineCache(s.device, &cache, nullptr, &s.pipelineCache);
    const bool cacheLoaded = cacheResult == VK_SUCCESS && !savedCache.empty();
    if (cacheResult != VK_SUCCESS) {
        cache.initialDataSize = 0; cache.pInitialData = nullptr;
        if (vkCreatePipelineCache(s.device, &cache, nullptr, &s.pipelineCache) != VK_SUCCESS) { error = "pipeline cache creation failed"; return EVulkanInitResult::Failed; }
    }
    std::cout << "[Vulkan] pipeline cache loaded bytes=" << (cacheLoaded ? savedCache.size() : 0) << '\n';
#ifdef _DEBUG
    bool validationSelfTest = false;
    for (int i = 1; i < __argc; ++i)
        if (std::string(__argv[i]) == "--vulkan-validation-selftest") validationSelfTest = true;
    if (validationSelfTest && validation) {
        VkSemaphoreCreateInfo invalid{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        invalid.flags = 1; // Deliberately violates the reserved-zero flags VUID.
        VkSemaphore semaphore = VK_NULL_HANDLE;
        if (vkCreateSemaphore(s.device, &invalid, nullptr, &semaphore) == VK_SUCCESS && semaphore)
            vkDestroySemaphore(s.device, semaphore, nullptr);
    }
#endif
    for (auto& slot : s.slots) {
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pool.queueFamilyIndex = s.family;
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        if (vkCreateCommandPool(s.device, &pool, nullptr, &slot.pool) != VK_SUCCESS) { error = "command pool failed"; return EVulkanInitResult::Failed; }
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; alloc.commandPool = slot.pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; alloc.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(s.device, &alloc, &slot.command) != VK_SUCCESS) { error = "command buffer failed"; return EVulkanInitResult::Failed; }
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (vkCreateFence(s.device, &fence, nullptr, &slot.fence) != VK_SUCCESS ||
            vkCreateSemaphore(s.device, &semaphore, nullptr, &slot.acquired) != VK_SUCCESS) { error = "frame sync creation failed"; return EVulkanInitResult::Failed; }
    }
    const uint8_t white[] = {255, 255, 255, 255};
    FRHITextureDesc whiteDesc; whiteDesc.width = whiteDesc.height = 1; whiteDesc.initialData = white;
    s.whiteTexture = CreateTexture(whiteDesc);
    if (!s.whiteTexture) { error = "default white texture creation failed"; return EVulkanInitResult::Failed; }
    const float farDepth=1.0f;
    FRHITextureDesc cubeDesc; cubeDesc.width=cubeDesc.height=1; cubeDesc.cube=true;
    cubeDesc.format=ERHIPixelFormat::Depth24; cubeDesc.depthStencil=true; cubeDesc.initialData=&farDepth;
    s.whiteCube=CreateTexture(cubeDesc);
    if (!s.whiteCube) { error="default depth cube creation failed"; return EVulkanInitResult::Failed; }
    return EVulkanInitResult::Ok;
}
void FVulkanDevice::WaitIdle() { if (state_->device) vkDeviceWaitIdle(state_->device); }
void FVulkanDevice::Shutdown() {
    auto& s = *state_;
    for(auto& callback:s.backbufferReadbacks) { FState::FReadback item; item.callback=std::move(callback); item.result.error="backbuffer was not presented"; s.readbacks.push_back(std::move(item)); }
    s.backbufferReadbacks.clear();
    if (s.device) {
        vkDeviceWaitIdle(s.device);
        UpdateCompletedSerial(true);
        PumpReadbacks();
        auto pending=std::move(s.readbacks); s.readbacks.clear(); s.readbackStats.pending=0;
        for(auto& item:pending) {
            if(item.staging.buffer) DestroyBuffer(s.device,item.staging);
            if(item.fence) vkDestroyFence(s.device,item.fence,nullptr);
            if(item.pool) vkDestroyCommandPool(s.device,item.pool,nullptr);
            if(item.result.error.empty()) item.result.error="Vulkan readback frame was not submitted"; ++s.readbackStats.failed;
            if(item.callback) item.callback(std::move(item.result));
        }
        s.whiteTexture.reset(); s.whiteCube.reset(); s.whiteArray.reset(); s.dummyStorage.reset();
        for (const auto& sampler : s.samplers) vkDestroySampler(s.device, sampler.second, nullptr);
        s.samplers.clear();
        if (s.pipelineCache) {
            size_t bytes = 0;
            if (vkGetPipelineCacheData(s.device, s.pipelineCache, &bytes, nullptr) == VK_SUCCESS && bytes) {
                std::vector<char> data(bytes);
                if (vkGetPipelineCacheData(s.device, s.pipelineCache, &bytes, data.data()) == VK_SUCCESS) {
                    std::error_code ec; std::filesystem::create_directories("Saved", ec);
                    std::ofstream out(s.pipelineCachePath, std::ios::binary | std::ios::trunc); out.write(data.data(), bytes);
                }
            }
        }
        s.pipelines.clear();
        s.computePipelines.clear();
        s.parameterDestinations.clear();
        if (s.pipelineCache) vkDestroyPipelineCache(s.device, s.pipelineCache, nullptr);
        s.pipelineCache = VK_NULL_HANDLE;
        for (auto& upload : s.pendingUploads) DestroyBuffer(s.device, upload.staging);
        s.pendingUploads.clear();
        for (auto retired : s.bufferOwner->retired) DestroyBuffer(s.device, retired.handles);
        s.bufferOwner->retired.clear();
        for (auto retired : s.bufferOwner->retiredImages) DestroyImage(s.device, retired.handles);
        s.bufferOwner->retiredImages.clear();
        for (auto image : s.bufferOwner->liveImages) DestroyImage(s.device, image);
        s.bufferOwner->liveImages.clear();
        for (auto handles : s.bufferOwner->live) DestroyBuffer(s.device, handles);
        s.bufferOwner->live.clear();
        for (auto image : s.offscreenColors) DestroyImage(s.device, image);
        for (auto image : s.offscreenDepths) DestroyImage(s.device, image);
        s.offscreenColors.clear(); s.offscreenDepths.clear();
        s.backbuffers.clear();
        for (auto sem : s.renderDone) vkDestroySemaphore(s.device, sem, nullptr);
        for (auto view : s.views) vkDestroyImageView(s.device, view, nullptr);
        if (s.swapchain) vkDestroySwapchainKHR(s.device, s.swapchain, nullptr);
        s.renderDone.clear(); s.views.clear(); s.images.clear(); s.swapchain = VK_NULL_HANDLE;
        for (auto& slot : s.slots) {
            for (auto pool : slot.descriptorPools) vkDestroyDescriptorPool(s.device, pool, nullptr);
            for (auto& block : slot.uniformBlocks) {
                if (block.mapped) vkUnmapMemory(s.device, block.handles.memory);
                DestroyBuffer(s.device, block.handles);
            }
            for (auto& block : slot.transfers) {
                vkUnmapMemory(s.device, block.handles.memory);
                DestroyBuffer(s.device, block.handles);
            }
            for (auto handles : slot.staged) DestroyBuffer(s.device, handles);
            slot.staged.clear();
            if (slot.acquired) vkDestroySemaphore(s.device, slot.acquired, nullptr);
            if (slot.fence) vkDestroyFence(s.device, slot.fence, nullptr);
            if (slot.pool) vkDestroyCommandPool(s.device, slot.pool, nullptr);
            slot = FState::FSlot{};
        }
        s.bufferOwner->device = VK_NULL_HANDLE;
        vkDestroyDevice(s.device, nullptr); s.device = VK_NULL_HANDLE;
    }
    if (!s.device && !s.readbacks.empty()) PumpReadbacks();
    if (s.surface) vkDestroySurfaceKHR(s.instance, s.surface, nullptr);
    if (s.messenger) vkDestroyDebugUtilsMessengerEXT(s.instance, s.messenger, nullptr);
    if (s.instance) vkDestroyInstance(s.instance, nullptr);
    s.surface = VK_NULL_HANDLE; s.messenger = VK_NULL_HANDLE; s.instance = VK_NULL_HANDLE;
    s.physical = VK_NULL_HANDLE; s.queue = VK_NULL_HANDLE; s.resize = true; s.begun = false;
    s.canCapture = false; s.offscreenRendered = false; s.slot = 0;
    s.completedSerial = 0; s.bufferOwner->submittedSerial = 0; s.bufferOwner->pendingUploads = 0; s.bufferOwner->frameActive = false;
}
void FVulkanDevice::RequestResize(int width, int height) {
    state_->requestedWidth = width; state_->requestedHeight = height; state_->resize = true;
}
uint32_t FVulkanDevice::ValidationMessageCount() const { return state_->validationMessages.load(); }
uint32_t FVulkanDevice::MinimizedFrameCount() const { return state_->minimizedFrames.load(); }
uint64_t FVulkanDevice::RetiredBufferReleaseCount() const { return state_->bufferOwner->releaseCount; }
uint64_t FVulkanDevice::RetiredTextureReleaseCount() const { return state_->bufferOwner->imageReleaseCount; }
std::uint64_t FVulkanDevice::GetUITextureHandle(FRHITexture& texture) {
#ifndef GAME_BUILD
    auto* renderer=FImGuiVulkanRenderer::ActiveFor(*this);
    return renderer ? renderer->RegisterTexture(texture) : 0;
#else
    (void)texture; return 0;
#endif
}
FRHIUIUV FVulkanDevice::UITextureUV() const { return {0,0,1,1}; }
std::uint64_t FVulkanDevice::CurrentFrameRetireSerial() const {
    return state_->bufferOwner->submittedSerial + (state_->begun ? 1u : 0u);
}
std::uint64_t FVulkanDevice::CompletedFrameSerial() const { return state_->completedSerial; }
VkBuffer FVulkanRetirementTestAccess::Handle(const FVulkanDevice&, const FRHIBuffer& buffer) {
    auto* vk = dynamic_cast<const FVulkanBuffer*>(&buffer);
    return vk ? vk->Handle() : VK_NULL_HANDLE;
}
bool FVulkanRetirementTestAccess::Pending(const FVulkanDevice& device, VkBuffer buffer) {
    const auto& retired = device.state_->bufferOwner->retired;
    return std::any_of(retired.begin(), retired.end(), [buffer](const auto& item) { return item.handles.buffer == buffer; });
}
void FVulkanRetirementTestAccess::Collect(FVulkanDevice& device) { device.CollectRetiredBuffers(); }
void FVulkanDevice::CollectRetiredBuffers() {
    auto& s = *state_;
    auto& retired = s.bufferOwner->retired;
    retired.erase(std::remove_if(retired.begin(), retired.end(), [&](const FBufferOwner::FRetired& entry) {
        if (entry.afterSerial > s.completedSerial) return false;
        DestroyBuffer(s.device, entry.handles); ++s.bufferOwner->releaseCount; return true;
    }), retired.end());
}
FVulkanNativeInfo FVulkanDevice::NativeInfo() const {
    const auto& s = *state_;
    FVulkanNativeInfo result;
    result.instance=s.instance; result.physicalDevice=s.physical; result.device=s.device;
    result.graphicsQueue=s.queue; result.queueFamily=s.family;
    result.swapchainImageCount=static_cast<uint32_t>(s.images.size()); result.swapchainFormat=s.format;
    VkSurfaceCapabilitiesKHR caps{};
    if (s.physical && s.surface && vkGetPhysicalDeviceSurfaceCapabilitiesKHR(s.physical,s.surface,&caps)==VK_SUCCESS)
        result.minImageCount=(std::max)(2u,caps.minImageCount);
    return result;
}
VkCommandBuffer FVulkanDevice::CurrentFrameCommandBuffer() const {
    const auto& s=*state_;
    return s.begun && !s.activeCommands ? s.slots[s.slot].command : VK_NULL_HANDLE;
}
void FVulkanDevice::InvalidateCachedCommandState() {
    // RHI command lists bind pipeline and descriptors explicitly for each pass;
    // there is no device-wide cached binding once the active pass has ended.
}
bool FVulkanDevice::BackbufferStored() const { return state_->begun && state_->swapchainRendered; }
bool FVulkanDevice::UsesLegacyPresentCopy() const { return state_->begun && state_->offscreenRendered; }
FRHITexture* FVulkanDevice::BackbufferTexture() {
    auto& s=*state_;
    return s.begun && s.image < s.backbuffers.size() ? s.backbuffers[s.image].get() : nullptr;
}
bool FVulkanDevice::BeginFrame() {
    auto& s = *state_;
    if (!s.device) return false;
    PumpReadbacks();
    if (s.requestedWidth <= 0 || s.requestedHeight <= 0) { ++s.minimizedFrames; return false; }
    if (s.resize) {
        vkDeviceWaitIdle(s.device);
        UpdateCompletedSerial(true); PumpReadbacks();
        VkSurfaceCapabilitiesKHR caps{}; vkGetPhysicalDeviceSurfaceCapabilitiesKHR(s.physical, s.surface, &caps);
        uint32_t count = 0;
        VkSurfaceFormatKHR chosen{};
        if (!ChooseSurfaceFormat(s.physical, s.surface, chosen)) return false;
        VkExtent2D extent = caps.currentExtent;
        if (extent.width == (std::numeric_limits<uint32_t>::max)()) {
            extent.width = (std::clamp)(static_cast<uint32_t>(s.requestedWidth), caps.minImageExtent.width, caps.maxImageExtent.width);
            extent.height = (std::clamp)(static_cast<uint32_t>(s.requestedHeight), caps.minImageExtent.height, caps.maxImageExtent.height);
        }
        if (!extent.width || !extent.height) return false;
        uint32_t imageCount = caps.minImageCount + 1;
        if (caps.maxImageCount) imageCount = (std::min)(imageCount, caps.maxImageCount);
        VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR}; ci.surface = s.surface;
        ci.minImageCount = imageCount; ci.imageFormat = chosen.format; ci.imageColorSpace = chosen.colorSpace;
        ci.imageExtent = extent; ci.imageArrayLayers = 1; ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) ci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.preTransform = caps.currentTransform;
        ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR; ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        ci.clipped = VK_FALSE;
        const VkSwapchainKHR oldSwapchain = s.swapchain;
        ci.oldSwapchain = oldSwapchain;
        VkSwapchainKHR newSwapchain = VK_NULL_HANDLE;
        const VkResult created = vkCreateSwapchainKHR(s.device, &ci, nullptr, &newSwapchain);
        s.backbuffers.clear();
        for (auto sem : s.renderDone) vkDestroySemaphore(s.device, sem, nullptr);
        for (auto view : s.views) vkDestroyImageView(s.device, view, nullptr);
        for (auto image : s.offscreenColors) DestroyImage(s.device, image);
        for (auto image : s.offscreenDepths) DestroyImage(s.device, image);
        s.offscreenColors.clear(); s.offscreenDepths.clear();
        s.renderDone.clear(); s.views.clear(); s.images.clear();
        if (oldSwapchain) vkDestroySwapchainKHR(s.device, oldSwapchain, nullptr);
        s.swapchain = VK_NULL_HANDLE;
        if (created != VK_SUCCESS) return false;
        s.swapchain = newSwapchain; s.format = chosen.format; s.extent = extent;
        s.canCapture = (ci.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
        s.canCopyToSwapchain = (ci.imageUsage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0;
        vkGetSwapchainImagesKHR(s.device, s.swapchain, &count, nullptr); s.images.resize(count);
        vkGetSwapchainImagesKHR(s.device, s.swapchain, &count, s.images.data());
        s.views.assign(count, VK_NULL_HANDLE); s.renderDone.assign(count, VK_NULL_HANDLE);
        for (uint32_t i = 0; i < count; ++i) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = s.images[i];
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = s.format;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            if (vkCreateImageView(s.device, &vi, nullptr, &s.views[i]) != VK_SUCCESS ||
                vkCreateSemaphore(s.device, &sem, nullptr, &s.renderDone[i]) != VK_SUCCESS) return false;
            FRHITextureDesc desc; desc.width=static_cast<int>(extent.width); desc.height=static_cast<int>(extent.height);
            desc.format=s.format == VK_FORMAT_B8G8R8A8_UNORM ? ERHIPixelFormat::BGRA8 : ERHIPixelFormat::RGBA8;
            desc.renderTarget=true; desc.shaderResource=false;
            FImageHandles handles{}; handles.image=s.images[i]; handles.view=s.views[i];
            s.backbuffers.push_back(std::make_unique<FVulkanTexture>(desc,s.bufferOwner,handles,1,false));
        }
        std::cout << "[Vulkan] swapchain " << extent.width << 'x' << extent.height << " format=" << s.format << " present=FIFO\n";
        s.resize = false;
    }
    auto& slot = s.slots[s.slot];
    if (vkWaitForFences(s.device, 1, &slot.fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) return false;
    for (auto pool : slot.descriptorPools) vkResetDescriptorPool(s.device, pool, 0);
    for (auto& block : slot.uniformBlocks) block.used = 0;
    for (auto& block : slot.transfers) block.used = 0;
    UpdateCompletedSerial();
    PumpReadbacks();
    for (auto handles : slot.staged) DestroyBuffer(s.device, handles);
    slot.staged.clear();
    CollectRetiredBuffers();
    auto& retiredImages = s.bufferOwner->retiredImages;
    retiredImages.erase(std::remove_if(retiredImages.begin(), retiredImages.end(), [&](const FBufferOwner::FRetiredImage& entry) {
        if (entry.afterSerial > s.completedSerial) return false;
        DestroyImage(s.device, entry.handles); ++s.bufferOwner->imageReleaseCount; return true;
    }), retiredImages.end());
    VkResult acquired = vkAcquireNextImageKHR(s.device, s.swapchain, UINT64_MAX, slot.acquired, VK_NULL_HANDLE, &s.image);
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) { s.resize = true; return false; }
    if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) return false;
    if (acquired == VK_SUBOPTIMAL_KHR) s.resize = true;
    if (vkResetFences(s.device, 1, &slot.fence) != VK_SUCCESS || vkResetCommandPool(s.device, slot.pool, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(slot.command, &begin) != VK_SUCCESS) return false;
    s.bufferOwner->frameActive = true;
    for (const auto& upload : s.pendingUploads) {
        VkBufferMemoryBarrier2 before{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
        before.srcStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT; before.srcAccessMask=VK_ACCESS_2_MEMORY_READ_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT;
        before.dstStageMask=VK_PIPELINE_STAGE_2_TRANSFER_BIT; before.dstAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT;
        before.srcQueueFamilyIndex=before.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        before.buffer=upload.destination; before.offset=upload.offset; before.size=upload.bytes;
        VkDependencyInfo beforeDependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; beforeDependency.bufferMemoryBarrierCount=1; beforeDependency.pBufferMemoryBarriers=&before;
        vkCmdPipelineBarrier2(slot.command,&beforeDependency);
        VkBufferCopy copy{0, upload.offset, upload.bytes};
        vkCmdCopyBuffer(slot.command, upload.staging.buffer, upload.destination, 1, &copy);
        VkBufferMemoryBarrier2 bufferBarrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
        bufferBarrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; bufferBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        bufferBarrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        bufferBarrier.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        bufferBarrier.srcQueueFamilyIndex = bufferBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bufferBarrier.buffer = upload.destination; bufferBarrier.offset = upload.offset; bufferBarrier.size = upload.bytes;
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dependency.bufferMemoryBarrierCount = 1; dependency.pBufferMemoryBarriers = &bufferBarrier;
        vkCmdPipelineBarrier2(slot.command, &dependency);
        slot.staged.push_back(upload.staging);
    }
    s.pendingUploads.clear();
    s.bufferOwner->pendingUploads = 0;
    s.begun = true; s.offscreenRendered = false; s.swapchainRendered = false;
    return true;
}
void FVulkanDevice::ClearAndPresent(const float rgba[4]) {
    auto& s = *state_; if (!s.begun) return;
    auto& slot = s.slots[s.slot];
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE; barrier.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT; barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; barrier.image = s.images[s.image];
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dep.imageMemoryBarrierCount = 1; dep.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(slot.command, &dep);
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; attachment.imageView = s.views[s.image];
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE; std::memcpy(attachment.clearValue.color.float32, rgba, 4 * sizeof(float));
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO}; rendering.renderArea.extent = s.extent;
    rendering.layerCount = 1; rendering.colorAttachmentCount = 1; rendering.pColorAttachments = &attachment;
    vkCmdBeginRendering(slot.command, &rendering); vkCmdEndRendering(slot.command);
    s.backbuffers[s.image]->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    s.swapchainRendered = true;
    PresentRendered();
}
void FVulkanDevice::PresentRendered() {
    auto& s = *state_; if (!s.begun) return;
    if (s.image < s.backbuffers.size() && s.backbuffers[s.image]->layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
        s.swapchainRendered = true;
    auto& slot = s.slots[s.slot];
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = s.images[s.image]; barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dep.imageMemoryBarrierCount = 1; dep.pImageMemoryBarriers = &barrier;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT; barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    if (!s.offscreenRendered && !s.swapchainRendered) {
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE; barrier.srcAccessMask = 0; barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    }
    if (s.offscreenRendered) {
        VkImageMemoryBarrier2 copyBarriers[2]{};
        copyBarriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        copyBarriers[0].srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        copyBarriers[0].srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        copyBarriers[0].dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; copyBarriers[0].dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        copyBarriers[0].oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; copyBarriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        copyBarriers[0].srcQueueFamilyIndex = copyBarriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        copyBarriers[0].image = s.offscreenColors[s.image].image; copyBarriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        copyBarriers[1] = copyBarriers[0]; copyBarriers[1].srcStageMask = VK_PIPELINE_STAGE_2_NONE; copyBarriers[1].srcAccessMask = 0;
        copyBarriers[1].dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT; copyBarriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        copyBarriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; copyBarriers[1].image = s.images[s.image];
        VkDependencyInfo copyDependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; copyDependency.imageMemoryBarrierCount = 2; copyDependency.pImageMemoryBarriers = copyBarriers;
        vkCmdPipelineBarrier2(slot.command, &copyDependency);
        VkImageCopy copy{}; copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; copy.dstSubresource = copy.srcSubresource;
        copy.extent = {s.extent.width, s.extent.height, 1};
        vkCmdCopyImage(slot.command, s.offscreenColors[s.image].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       s.images[s.image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    }
    if (!s.backbufferReadbacks.empty()) {
        auto requests=std::move(s.backbufferReadbacks); s.backbufferReadbacks.clear();
        for(auto& callback:requests) {
            if(!s.canCapture || barrier.oldLayout==VK_IMAGE_LAYOUT_UNDEFINED) {
                FState::FReadback item; item.callback=std::move(callback); item.result.error="Vulkan backbuffer is unavailable for capture";
                s.readbacks.push_back(std::move(item)); continue;
            }
            s.backbuffers[s.image]->layout=barrier.oldLayout;
            --s.readbackStats.requests;
            ReadbackTexture(*s.backbuffers[s.image],[callback=std::move(callback)](FRHIReadbackResult&& result) mutable {
                if(result.ok && result.format==ERHIPixelFormat::BGRA8) {
                    for(size_t i=0;i+3<result.bytes.size();i+=4) std::swap(result.bytes[i],result.bytes[i+2]);
                    result.format=ERHIPixelFormat::RGBA8;
                }
                if(callback) callback(std::move(result));
            });
        }
    }
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_NONE; barrier.dstAccessMask = 0;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier2(slot.command, &dep); vkEndCommandBuffer(slot.command);
    if (s.image < s.backbuffers.size()) s.backbuffers[s.image]->layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.waitSemaphoreCount = 1; submit.pWaitSemaphores = &slot.acquired;
    submit.pWaitDstStageMask = &waitStage; submit.commandBufferCount = 1; submit.pCommandBuffers = &slot.command;
    submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &s.renderDone[s.image];
    if (vkQueueSubmit(s.queue, 1, &submit, slot.fence) == VK_SUCCESS) {
        slot.serial = ++s.bufferOwner->submittedSerial;
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR}; present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &s.renderDone[s.image]; present.swapchainCount = 1; present.pSwapchains = &s.swapchain; present.pImageIndices = &s.image;
        VkResult result = vkQueuePresentKHR(s.queue, &present);
        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) s.resize = true;
    } else {
        for(auto& item:s.readbacks) if(!item.fence && item.serial==s.bufferOwner->submittedSerial+1) {
            item.serial=0; item.result.error="Vulkan readback frame submission failed";
        }
    }
    s.bufferOwner->frameActive = false;
    s.begun = false; s.slot = (s.slot + 1) % 2;
}
FVulkanCommandList::FVulkanCommandList(FVulkanDevice& device) : device_(device), bindings_(std::make_unique<FBindings>()) {
    if (!device_.state_->begun) error_ = "Vulkan command list requires an active frame";
}
FVulkanCommandList::~FVulkanCommandList() { if (rendering_) EndRenderPass(); }
bool FVulkanCommandList::Transition(FRHIBuffer& buffer, ERHIAccess before, ERHIAccess after) {
    auto& s=*device_.state_; auto* native=dynamic_cast<FVulkanBuffer*>(&buffer);
    if (!s.begun || rendering_ || !native || !native->IsValidFor(s.bufferOwner) || after==ERHIAccess::Undefined) {
        error_="invalid Vulkan buffer transition"; return false;
    }
    const auto access=[](ERHIAccess value) -> std::pair<VkPipelineStageFlags2,VkAccessFlags2> {
        switch(value) {
        case ERHIAccess::ShaderRead: return {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,VK_ACCESS_2_SHADER_STORAGE_READ_BIT};
        case ERHIAccess::ShaderWrite: return {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,VK_ACCESS_2_SHADER_STORAGE_READ_BIT|VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT};
        case ERHIAccess::TransferSrc: return {VK_PIPELINE_STAGE_2_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_READ_BIT};
        case ERHIAccess::TransferDst: return {VK_PIPELINE_STAGE_2_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT};
        default: return {VK_PIPELINE_STAGE_2_NONE,0};
        }
    };
    const auto src=access(before),dst=access(after);
    VkBufferMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    barrier.srcStageMask=src.first; barrier.srcAccessMask=src.second; barrier.dstStageMask=dst.first; barrier.dstAccessMask=dst.second;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; barrier.buffer=native->Handle(); barrier.size=VK_WHOLE_SIZE;
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dep.bufferMemoryBarrierCount=1; dep.pBufferMemoryBarriers=&barrier;
    vkCmdPipelineBarrier2(s.slots[s.slot].command,&dep); return true;
}
void FVulkanCommandList::Transition(FRHITexture& texture, ERHIAccess before, ERHIAccess after) {
    auto& s=*device_.state_; auto* native=dynamic_cast<FVulkanTexture*>(&texture);
    if (!s.begun || rendering_ || !native || !native->IsValidFor(s.bufferOwner)) { error_="invalid Vulkan transition or active render pass"; return; }
    struct FAccess { VkPipelineStageFlags2 stage; VkAccessFlags2 access; VkImageLayout layout; };
    const auto mapping=[](ERHIAccess access) -> FAccess {
        switch(access) {
        case ERHIAccess::RenderTarget:return {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        case ERHIAccess::DepthWrite:return {VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        case ERHIAccess::DepthRead:return {VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        case ERHIAccess::ShaderRead:return {VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT|VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        case ERHIAccess::ShaderWrite:return {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,VK_ACCESS_2_SHADER_STORAGE_READ_BIT|VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,VK_IMAGE_LAYOUT_GENERAL};
        case ERHIAccess::TransferSrc:return {VK_PIPELINE_STAGE_2_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_READ_BIT,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
        case ERHIAccess::TransferDst:return {VK_PIPELINE_STAGE_2_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL};
        case ERHIAccess::Present:return {VK_PIPELINE_STAGE_2_NONE,0,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
        default:return {VK_PIPELINE_STAGE_2_NONE,0,VK_IMAGE_LAYOUT_UNDEFINED};
        }
    };
    auto src=mapping(before), dst=mapping(after);
    if (after==ERHIAccess::Undefined) { error_="cannot transition to undefined Vulkan access"; return; }
    if (src.layout!=native->layout) {
        src.layout=native->layout;
        if (src.layout!=VK_IMAGE_LAYOUT_UNDEFINED) { src.stage=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT; src.access=VK_ACCESS_2_MEMORY_READ_BIT|VK_ACCESS_2_MEMORY_WRITE_BIT; }
        else { src.stage=VK_PIPELINE_STAGE_2_NONE; src.access=0; }
    }
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask=src.stage; barrier.srcAccessMask=src.access; barrier.dstStageMask=dst.stage; barrier.dstAccessMask=dst.access;
    barrier.oldLayout=src.layout; barrier.newLayout=dst.layout; barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    const VkImageAspectFlags aspect=texture.Desc().format==ERHIPixelFormat::Depth24 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.image=native->handles_.image; barrier.subresourceRange={aspect,0,native->mipLevels,0,texture.Desc().cube ? 6u : (std::max)(1u,texture.Desc().arrayLayers)};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dep.imageMemoryBarrierCount=1; dep.pImageMemoryBarriers=&barrier;
    vkCmdPipelineBarrier2(s.slots[s.slot].command,&dep); native->layout=dst.layout;
}
void FVulkanCommandList::BeginRenderPass(const FRHIRenderPassDesc& desc) {
    auto& s = *device_.state_;
    if (!s.begun || rendering_) {
        error_ = "unsupported Vulkan render pass attachment"; return;
    }
    auto command = s.slots[s.slot].command;
    const bool explicitTarget = desc.depth.texture || (!desc.colors.empty() && desc.colors[0].texture);
    if (explicitTarget) {
        if (desc.colors.size() > 8 || desc.width <= 0 || desc.height <= 0) { error_ = "invalid Vulkan render target dimensions"; return; }
        std::vector<VkRenderingAttachmentInfo> colors;
        const auto load = [](ERHILoadOp op) { return op == ERHILoadOp::Clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : op == ERHILoadOp::Load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE; };
        for (const auto& attachment : desc.colors) {
            auto* target = dynamic_cast<FVulkanTexture*>(attachment.texture);
            if (!target || !target->IsValidFor(s.bufferOwner)) { error_ = "invalid Vulkan color attachment"; return; }
            TransitionImage(command, target->handles_.image, VK_IMAGE_ASPECT_COLOR_BIT, 0, target->mipLevels, target->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            target->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; color.imageView = target->handles_.view;
            color.imageLayout = target->layout; color.loadOp = load(attachment.load);
            color.storeOp = attachment.store == ERHIStoreOp::Store ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
            if (target->Desc().format == ERHIPixelFormat::RG32UI) std::memcpy(color.clearValue.color.uint32, attachment.clearUnsigned.data(), sizeof(color.clearValue.color.uint32));
            else std::memcpy(color.clearValue.color.float32, attachment.clear.data(), sizeof(color.clearValue.color.float32));
            colors.push_back(color);
        }
        VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        if (desc.depth.texture) {
            auto* target = dynamic_cast<FVulkanTexture*>(desc.depth.texture);
            if (!target || !target->IsValidFor(s.bufferOwner)) { error_ = "invalid Vulkan depth attachment"; return; }
            const auto depthLayout=target->layout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ? target->layout : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            if (target->Desc().cube && desc.depth.cubeFace >= 6) { error_="invalid Vulkan cube face"; return; }
            TransitionImage(command, target->handles_.image, VK_IMAGE_ASPECT_DEPTH_BIT, 0, target->mipLevels, target->layout, depthLayout,target->Desc().cube ? 6u : 1u);
            target->layout = depthLayout; depth.imageView = target->Desc().cube ? target->handles_.faces[desc.depth.cubeFace] : target->handles_.view; depth.imageLayout = target->layout;
            depth.loadOp = load(desc.depth.load);
            // A read-only attachment must preserve depth without a store access.
            depth.storeOp = depthLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL ? VK_ATTACHMENT_STORE_OP_NONE
                : desc.depth.store == ERHIStoreOp::Store ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
            depth.clearValue.depthStencil = {desc.depth.clearDepth, 0};
        }
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
        info.renderArea = {{desc.x, desc.y}, {static_cast<uint32_t>(desc.width), static_cast<uint32_t>(desc.height)}};
        info.layerCount = 1; info.colorAttachmentCount = static_cast<uint32_t>(colors.size()); info.pColorAttachments = colors.data();
        info.pDepthAttachment = desc.depth.texture ? &depth : nullptr; vkCmdBeginRendering(command, &info);
        const bool cubeDepth=desc.depth.texture && desc.depth.texture->Desc().cube;
        const bool inverted = FVulkanDevice::InvertsViewportY(cubeDepth);
        VkViewport viewport{static_cast<float>(desc.x), static_cast<float>(inverted ? desc.y + desc.height : desc.y),
                            static_cast<float>(desc.width), static_cast<float>(inverted ? -desc.height : desc.height), 0.0f, 1.0f};
        VkRect2D scissor = info.renderArea; vkCmdSetViewport(command, 0, 1, &viewport); vkCmdSetScissor(command, 0, 1, &scissor);
        vkCmdSetCullMode(command, VK_CULL_MODE_NONE); rendering_ = true; defaultTarget_ = false; activePass_ = desc; s.activeCommands = this; return;
    }
    if (!s.canCopyToSwapchain) { error_ = "Vulkan swapchain copy unavailable"; return; }
    if (s.offscreenColors.empty()) { s.offscreenColors.resize(s.images.size()); s.offscreenDepths.resize(s.images.size()); }
    auto& colorTarget = s.offscreenColors[s.image]; auto& depthTarget = s.offscreenDepths[s.image];
    if (!colorTarget.image && !CreateNativeImage(*s.bufferOwner, s.extent, LegacyCubeColorFormat(s.format),
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, colorTarget)) {
        error_ = "Vulkan offscreen color allocation failed"; return;
    }
    if (!depthTarget.image && !CreateNativeImage(*s.bufferOwner, s.extent, VK_FORMAT_D32_SFLOAT,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, depthTarget)) {
        error_ = "Vulkan offscreen depth allocation failed"; return;
    }
    VkImageMemoryBarrier2 barriers[2]{};
    barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barriers[0].srcStageMask = VK_PIPELINE_STAGE_2_NONE; barriers[0].dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    barriers[0].dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barriers[0].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; barriers[0].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barriers[0].image = colorTarget.image; barriers[0].srcQueueFamilyIndex = barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barriers[1] = barriers[0]; barriers[1].dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    barriers[1].dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL; barriers[1].image = depthTarget.image;
    barriers[1].subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dependency.imageMemoryBarrierCount = 2; dependency.pImageMemoryBarriers = barriers;
    vkCmdPipelineBarrier2(command, &dependency);
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; color.imageView = colorTarget.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color.float32[3] = 1.0f;
    if (!desc.colors.empty()) std::memcpy(color.clearValue.color.float32, desc.colors[0].clear.data(), 4 * sizeof(float));
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO}; info.renderArea.extent = s.extent;
    info.layerCount = 1; info.colorAttachmentCount = 1; info.pColorAttachments = &color;
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; depth.imageView = depthTarget.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL; depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE; depth.clearValue.depthStencil = {desc.depth.clearDepth, 0};
    info.pDepthAttachment = &depth;
    vkCmdBeginRendering(command, &info);
    vkCmdSetCullMode(command, VK_CULL_MODE_NONE);
    VkViewport viewport{0.0f, static_cast<float>(s.extent.height), static_cast<float>(s.extent.width), -static_cast<float>(s.extent.height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, s.extent}; vkCmdSetViewport(command, 0, 1, &viewport); vkCmdSetScissor(command, 0, 1, &scissor);
    rendering_ = true; defaultTarget_ = true; activePass_ = desc; s.activeCommands = this;
}
void FVulkanCommandList::EndRenderPass() {
    if (!rendering_) { error_ = "Vulkan render pass is not active"; return; }
    vkCmdEndRendering(device_.state_->slots[device_.state_->slot].command); rendering_ = false;
    device_.state_->activeCommands = nullptr;
    if (defaultTarget_) device_.state_->offscreenRendered = true;
    else for (const auto& color : activePass_.colors)
        if (color.texture == device_.BackbufferTexture())
            device_.state_->swapchainRendered = color.store == ERHIStoreOp::Store;
}
bool FVulkanCommandList::SuspendForTransfer() {
    if (!rendering_ || defaultTarget_) return false;
    vkCmdEndRendering(device_.state_->slots[device_.state_->slot].command);
    rendering_ = false; device_.state_->activeCommands = nullptr; return true;
}
bool FVulkanCommandList::ResumeAfterTransfer() {
    auto pass = activePass_;
    for (auto& color : pass.colors) color.load = ERHILoadOp::Load;
    pass.depth.load = ERHILoadOp::Load;
    BeginRenderPass(pass);
    if (rendering_ && pipeline_) {
        vkCmdSetCullMode(device_.state_->slots[device_.state_->slot].command,
                         currentCull_ == ERHICullMode::Back ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE);
    }
    return rendering_ && error_.empty();
}
void FVulkanCommandList::SetPipeline(FRHIGraphicsPipeline& pipeline) {
    auto* native = dynamic_cast<FVulkanGraphicsPipeline*>(&pipeline);
    if (!native || !rendering_) { error_ = "invalid Vulkan pipeline or render pass"; return; }
    computeShader_=nullptr; pipeline_ = native; constants_.assign(native->reflection.pushConstantSize, 0);
    bindings_->blocks.clear(); bindings_->textures.clear();
    for (const auto& binding : native->reflection.bindings) {
        if (binding.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)
            bindings_->blocks.push_back({binding.set, binding.binding, std::vector<uint8_t>(binding.blockSize, 0)});
        else if (binding.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
            bindings_->textures.push_back({binding.set, binding.binding, nullptr, binding.cube});
    }
    vkCmdBindPipeline(device_.state_->slots[device_.state_->slot].command, VK_PIPELINE_BIND_POINT_GRAPHICS, native->pipeline);
    currentCull_ = native->cullMode;
    vkCmdSetCullMode(device_.state_->slots[device_.state_->slot].command, currentCull_ == ERHICullMode::Back ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE);
}
bool FVulkanCommandList::SetComputeShader(FRHIShader& shader) {
    auto* native=dynamic_cast<FVulkanComputeShader*>(&shader);
    auto& s=*device_.state_;
    if (!native || !s.begun || rendering_ || native->device!=s.device) { error_="invalid Vulkan compute shader or active render pass"; return false; }
    pipeline_=nullptr; computeShader_=native; constants_.assign(native->reflection.pushConstantSize,0);
    bindings_->blocks.clear(); bindings_->textures.clear(); bindings_->storageBuffers.clear(); bindings_->storageImages.clear();
    for (const auto& b:native->reflection.bindings) {
        if (b.descriptorType==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) bindings_->blocks.push_back({b.set,b.binding,std::vector<uint8_t>(b.blockSize,0)});
        else if (b.descriptorType==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) bindings_->textures.push_back({b.set,b.binding,nullptr,b.cube,b.array});
        else if (b.descriptorType==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) bindings_->storageBuffers.push_back({b.name,b.binding,nullptr});
        else if (b.descriptorType==VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
            bindings_->storageImages.push_back({b.name, b.binding, nullptr, VK_NULL_HANDLE, b.array});
        else { error_="unsupported Vulkan compute descriptor: "+b.name; return false; }
    }
    vkCmdBindPipeline(s.slots[s.slot].command,VK_PIPELINE_BIND_POINT_COMPUTE,native->pipeline); return true;
}
bool FVulkanCommandList::SetStorageBuffer(const char* name, FRHIBuffer& buffer) {
    auto* native=dynamic_cast<FVulkanBuffer*>(&buffer);
    auto it=std::find_if(bindings_->storageBuffers.begin(),bindings_->storageBuffers.end(),[&](const auto& b){return name && b.name==name;});
    if (!computeShader_ || !native || native->Usage()!=ERHIBufferUsage::Storage || !native->IsValidFor(device_.state_->bufferOwner) || it==bindings_->storageBuffers.end()) {
        error_="invalid Vulkan compute storage buffer"; return false;
    }
    it->buffer=native; return true;
}
bool FVulkanCommandList::SetStorageImage(const char* name, FRHITexture& image, std::uint32_t mip) {
    auto* native=dynamic_cast<FVulkanTexture*>(&image);
    auto it=std::find_if(bindings_->storageImages.begin(),bindings_->storageImages.end(),[&](const auto& b){return name && b.name==name;});
    if (!computeShader_ || !native || !image.Desc().storage || !native->IsValidFor(device_.state_->bufferOwner) ||
        it==bindings_->storageImages.end() || mip >= native->mipLevels ||
        it->array != (image.Desc().cube || image.Desc().arrayLayers != 0)) {
        error_="invalid Vulkan compute storage image"; return false;
    }
    it->texture = native;
    it->view = native->handles_.storageMips.empty() ? native->handles_.view : native->handles_.storageMips[mip];
    return true;
}
void FVulkanCommandList::SetCullMode(ERHICullMode mode) {
    if (!rendering_) { error_ = "Vulkan render pass is not active"; return; }
    currentCull_ = mode;
    vkCmdSetCullMode(device_.state_->slots[device_.state_->slot].command, mode == ERHICullMode::Back ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE);
}
void FVulkanCommandList::SetVertexInput(const FRHIBuffer& vertex, const FRHIVertexLayout&, const FRHIBuffer* index) {
    auto* v = dynamic_cast<const FVulkanBuffer*>(&vertex); auto* i = dynamic_cast<const FVulkanBuffer*>(index);
    if (!v || !v->IsValidFor(device_.state_->bufferOwner) || (index && (!i || !i->IsValidFor(device_.state_->bufferOwner)))) { error_ = "invalid Vulkan vertex or index buffer"; return; }
    VkBuffer native = v->Handle(); VkDeviceSize offset = 0; auto command = device_.state_->slots[device_.state_->slot].command;
    vkCmdBindVertexBuffers(command, 0, 1, &native, &offset);
    if (i) vkCmdBindIndexBuffer(command, i->Handle(), 0, VK_INDEX_TYPE_UINT32);
}
void FVulkanCommandList::SetInstanceInput(FRHIBuffer& buffer, const FRHIVertexLayout&, std::uint32_t offset) {
    auto* native = dynamic_cast<FVulkanBuffer*>(&buffer); if (!native || !native->IsValidFor(device_.state_->bufferOwner)) { error_ = "invalid Vulkan instance buffer"; return; }
    VkBuffer handle = native->Handle(); VkDeviceSize start = offset;
    vkCmdBindVertexBuffers(device_.state_->slots[device_.state_->slot].command, 1, 1, &handle, &start);
}
void FVulkanCommandList::SetTexture(unsigned unit, const FRHITexture& texture) {
    SetTextureMinFilter(unit, texture, texture.Desc().minFilter);
}
void FVulkanCommandList::SetTextureMinFilter(unsigned unit, const FRHITexture& texture, ERHITextureFilter minFilter) {
    const auto* native = dynamic_cast<const FVulkanTexture*>(&texture);
    if (!native || !native->IsValidFor(device_.state_->bufferOwner) || unit >= bindings_->textures.size()) { error_ = "invalid Vulkan texture"; return; }
    bindings_->textures[unit].texture = native;
    bindings_->textures[unit].minFilter = minFilter;
}
void FVulkanCommandList::SetUniformBytes(int location, const void* bytes, size_t size) {
    if (location < 0) return;
    if (computeShader_) {
        const auto* shader=static_cast<FVulkanComputeShader*>(computeShader_);
        if (static_cast<size_t>(location)<shader->reflection.blockMembers.size()) {
            const auto& member=shader->reflection.blockMembers[location];
            auto block=std::find_if(bindings_->blocks.begin(),bindings_->blocks.end(),[&](const auto& b){return b.set==member.set && b.binding==member.binding;});
            if (block==bindings_->blocks.end() || size>member.size || member.offset+size>block->bytes.size()) { error_="Vulkan compute uniform out of range"; return; }
            std::memcpy(block->bytes.data()+member.offset,bytes,size); return;
        }
        const auto index=static_cast<size_t>(location)-shader->reflection.blockMembers.size();
        if (index>=shader->reflection.pushConstants.size()) { error_="invalid Vulkan compute uniform location"; return; }
        const auto& member=shader->reflection.pushConstants[index];
        if (size>member.size || member.offset+size>constants_.size()) { error_="Vulkan compute push constant out of range"; return; }
        std::memcpy(constants_.data()+member.offset,bytes,size); return;
    }
    if (static_cast<size_t>(location) + size > constants_.size()) { error_ = "Vulkan push constant out of range"; return; }
    std::memcpy(constants_.data() + location, bytes, size);
}
void FVulkanCommandList::SetUniform(int l, int v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, unsigned v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, float v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, const glm::vec2& v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, const glm::ivec2& v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, const glm::vec3& v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, const glm::vec4& v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, const glm::mat3& v) {
    float packed[12] = {}; for (size_t c = 0; c < 3; ++c) for (size_t r = 0; r < 3; ++r) packed[c * 4 + r] = v[c][r];
    if (computeShader_ && l >= 0) {
        const auto* shader=static_cast<FVulkanComputeShader*>(computeShader_);
        if (static_cast<size_t>(l)<shader->reflection.blockMembers.size()) {
            const auto& member=shader->reflection.blockMembers[l];
            if (member.matrixStride!=16) { error_="Vulkan compute mat3 matrix stride is not 16"; return; }
            SetUniformBytes(l, packed, 44); return;
        }
    }
    SetUniformBytes(l, packed, sizeof(packed));
}
void FVulkanCommandList::SetUniform(int l, const glm::mat4& v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniformArray(int l, const glm::vec3* v, std::uint32_t n) {
    if (!v || !n || l < 0) return;
    if (computeShader_) {
        const auto* shader=static_cast<FVulkanComputeShader*>(computeShader_);
        if (static_cast<size_t>(l)>=shader->reflection.blockMembers.size()) { error_="invalid Vulkan compute uniform array"; return; }
        const auto& member=shader->reflection.blockMembers[l];
        auto block=std::find_if(bindings_->blocks.begin(),bindings_->blocks.end(),[&](const auto& b){return b.set==member.set && b.binding==member.binding;});
        const size_t needed=(static_cast<size_t>(n)-1)*member.arrayStride+sizeof(glm::vec3);
        if (block==bindings_->blocks.end() || n>member.arrayCount || member.arrayStride<sizeof(glm::vec3) || needed>member.size || member.offset+needed>block->bytes.size()) {
            error_="Vulkan compute uniform array out of range"; return;
        }
        for (uint32_t i=0;i<n;++i) std::memcpy(block->bytes.data()+member.offset+i*member.arrayStride,&v[i],sizeof(glm::vec3));
        return;
    }
    std::vector<float> packed(static_cast<size_t>(n) * 4, 0.0f);
    for (uint32_t i = 0; i < n; ++i) for (size_t j = 0; j < 3; ++j) packed[i * 4 + j] = v[i][j];
    SetUniformBytes(l, packed.data(), packed.size() * sizeof(float));
}
void FVulkanCommandList::SetParameters(const FRHIGraphicsPipeline& pipeline, const void* params, const FShaderParameterLayout& layout) {
    auto* native = dynamic_cast<const FVulkanGraphicsPipeline*>(&pipeline);
    if (!native || native != pipeline_ || !params) { error_ = "invalid Vulkan parameter pipeline"; return; }
    const auto* data = static_cast<const uint8_t*>(params);
    for (const auto& binding : layout.bindings) {
        if (!native->destinations || binding.location < 0 || static_cast<size_t>(binding.location) >= native->destinations->size()) { error_ = "invalid Vulkan parameter location"; return; }
        const auto* source = data + binding.offset;
        for (const auto& destination : (*native->destinations)[binding.location]) {
            if (destination.sampler) {
                auto found = std::find_if(bindings_->textures.begin(), bindings_->textures.end(), [&](const auto& t) { return t.set == destination.set && t.binding == destination.binding; });
                auto* texture = *reinterpret_cast<FRHITexture* const*>(source);
                if (found == bindings_->textures.end() || (texture && (!dynamic_cast<FVulkanTexture*>(texture) || texture->Desc().cube != found->cube))) { error_ = "invalid Vulkan texture parameter"; return; }
                found->texture = static_cast<FVulkanTexture*>(texture); continue;
            }
            auto* bytes = &constants_;
            if (!destination.push) {
                auto found = std::find_if(bindings_->blocks.begin(), bindings_->blocks.end(), [&](const auto& b) { return b.set == destination.set && b.binding == destination.binding; });
                if (found == bindings_->blocks.end()) { error_ = "missing Vulkan uniform block"; return; }
                bytes = &found->bytes;
            }
            if (destination.offset > bytes->size() || destination.size > bytes->size() - destination.offset) { error_ = "Vulkan uniform exceeds reflected block"; return; }
            auto* target = bytes->data() + destination.offset;
            if (binding.type == EShaderParameterType::Vec3Array) {
                if (!binding.count || destination.arrayStride < sizeof(glm::vec3) || destination.size < sizeof(glm::vec3) ||
                    binding.count - 1 > (destination.size - sizeof(glm::vec3)) / destination.arrayStride) { error_ = "Vulkan uniform array exceeds reflected size"; return; }
                const auto* values = reinterpret_cast<const glm::vec3*>(source);
                for (uint32_t i = 0; i < binding.count; ++i) std::memcpy(target + i * destination.arrayStride, &values[i], sizeof(glm::vec3));
            } else if (binding.type == EShaderParameterType::Mat3) {
                if (destination.size < 44) { error_ = "Vulkan matrix exceeds reflected size"; return; }
                const auto& value = *reinterpret_cast<const glm::mat3*>(source);
                for (size_t column = 0; column < 3; ++column) std::memcpy(target + column * 16, &value[column], sizeof(glm::vec3));
            } else {
                size_t size = 4;
                if (binding.type == EShaderParameterType::Vec2 || binding.type == EShaderParameterType::IVec2) size = 8;
                else if (binding.type == EShaderParameterType::Vec3) size = 12;
                else if (binding.type == EShaderParameterType::Vec4) size = 16;
                else if (binding.type == EShaderParameterType::Mat4) size = 64;
                if (size > destination.size) { error_ = "Vulkan uniform size mismatch"; return; }
                std::memcpy(target, source, size);
            }
        }
    }
}
void FVulkanCommandList::Push() {
    auto* native = static_cast<FVulkanGraphicsPipeline*>(pipeline_);
    if (!native || !rendering_) { error_ = "missing Vulkan pipeline or render pass"; return; }
    auto& s = *device_.state_; auto& slot = s.slots[s.slot];
    std::vector<FVulkanTexture*> transitions;
    for (const auto& binding : bindings_->textures) {
        auto* texture = const_cast<FVulkanTexture*>(binding.texture ? binding.texture : dynamic_cast<FVulkanTexture*>((binding.cube ? s.whiteCube : s.whiteTexture).get()));
        if (!texture || !texture->IsValidFor(s.bufferOwner)) { error_ = "invalid Vulkan sampled texture"; return; }
        const bool readable=texture->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
            (texture->Desc().format==ERHIPixelFormat::Depth24 && texture->layout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        if (!readable &&
            std::find(transitions.begin(), transitions.end(), texture) == transitions.end()) transitions.push_back(texture);
    }
    if (!transitions.empty()) {
        if (!SuspendForTransfer()) { error_ = "cannot transition texture in this render pass"; return; }
        for (auto* texture : transitions) {
            const auto aspect = texture->Desc().format == ERHIPixelFormat::Depth24 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
            TransitionImage(slot.command, texture->handles_.image, aspect, 0, texture->mipLevels, texture->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,texture->Desc().cube ? 6u : 1u);
            texture->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        if (!ResumeAfterTransfer()) return;
    }
    auto samplerFor = [&](const FVulkanTexture& texture) -> VkSampler {
        const auto& desc = texture.Desc(); std::ostringstream key;
        key << static_cast<int>(desc.format==ERHIPixelFormat::RG32UI) << ':' << static_cast<int>(desc.minFilter) << ':' << static_cast<int>(desc.magFilter) << ':' << static_cast<int>(desc.addressU) << ':' << static_cast<int>(desc.addressV) << ':' << texture.anisotropy;
        const auto found = s.samplers.find(key.str()); if (found != s.samplers.end()) return found->second;
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        const bool integer=desc.format==ERHIPixelFormat::RG32UI;
        info.minFilter = integer || desc.minFilter == ERHITextureFilter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        info.magFilter = integer || desc.magFilter == ERHITextureFilter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        info.mipmapMode = !integer && desc.minFilter == ERHITextureFilter::LinearMipmapLinear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU = desc.addressU == ERHITextureAddress::Repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeV = desc.addressV == ERHITextureAddress::Repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; info.minLod = 0;
        info.maxLod = desc.minFilter == ERHITextureFilter::LinearMipmapLinear ? VK_LOD_CLAMP_NONE : 0.0f;
        info.anisotropyEnable = !integer && texture.anisotropy > 1.0f; info.maxAnisotropy = integer ? 1.0f : texture.anisotropy;
        VkSampler sampler = VK_NULL_HANDLE; if (vkCreateSampler(s.device, &info, nullptr, &sampler) != VK_SUCCESS) return VK_NULL_HANDLE;
        s.samplers.emplace(key.str(), sampler); return sampler;
    };
    const VkDeviceSize alignment = s.uniformAlignment;
    for (uint32_t set = 0; set < native->descriptorLayouts.size(); ++set) {
        const bool used = std::any_of(native->reflection.bindings.begin(), native->reflection.bindings.end(), [&](const auto& b) { return b.set == set; });
        if (!used) continue;
        VkDescriptorSet descriptor = VK_NULL_HANDLE;
        auto allocate = [&](VkDescriptorPool pool) {
            VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; info.descriptorPool = pool;
            info.descriptorSetCount = 1; info.pSetLayouts = &native->descriptorLayouts[set];
            return vkAllocateDescriptorSets(s.device, &info, &descriptor) == VK_SUCCESS;
        };
        bool allocated = false;
        for (auto pool : slot.descriptorPools) if (allocate(pool)) { allocated = true; break; }
        if (!allocated) {
            VkDescriptorPool pool = CreateVulkanDescriptorPool(s.device);
            if (!pool) { error_ = "Vulkan descriptor pool creation failed"; return; }
            slot.descriptorPools.push_back(pool);
            if (!allocate(pool)) { error_ = "Vulkan descriptor set allocation failed"; return; }
        }
        std::vector<VkDescriptorBufferInfo> buffers; std::vector<VkDescriptorImageInfo> images; std::vector<VkWriteDescriptorSet> writes;
        buffers.reserve(bindings_->blocks.size()); images.reserve(bindings_->textures.size()); writes.reserve(bindings_->blocks.size() + bindings_->textures.size());
        for (const auto& block : bindings_->blocks) if (block.set == set) {
            FVulkanDevice::FState::FSlot::FUniformBlock* target = nullptr; VkDeviceSize offset = 0;
            for (auto& candidate : slot.uniformBlocks) {
                const VkDeviceSize aligned = (candidate.used + alignment - 1) / alignment * alignment;
                if (aligned + block.bytes.size() <= candidate.capacity) { target = &candidate; offset = aligned; break; }
            }
            if (!target) {
                FVulkanDevice::FState::FSlot::FUniformBlock created; created.capacity = (std::max)(VkDeviceSize(65536), VkDeviceSize(block.bytes.size()));
                if (!CreateNativeBuffer(*s.bufferOwner, created.capacity, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, created.handles) ||
                    vkMapMemory(s.device, created.handles.memory, 0, created.capacity, 0, &created.mapped) != VK_SUCCESS) {
                    DestroyBuffer(s.device, created.handles); error_ = "Vulkan uniform ring allocation failed"; return;
                }
                slot.uniformBlocks.push_back(created); target = &slot.uniformBlocks.back(); offset = 0;
            }
            std::memcpy(static_cast<uint8_t*>(target->mapped) + offset, block.bytes.data(), block.bytes.size()); target->used = offset + block.bytes.size();
            buffers.push_back({target->handles.buffer, offset, block.bytes.size()});
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; write.dstSet = descriptor; write.dstBinding = block.binding;
            write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; write.pBufferInfo = &buffers.back(); writes.push_back(write);
        }
        for (const auto& binding : bindings_->textures) if (binding.set == set) {
            const auto* texture = binding.texture ? binding.texture : dynamic_cast<FVulkanTexture*>((binding.cube ? s.whiteCube : s.whiteTexture).get());
            if (!texture || !texture->IsValidFor(s.bufferOwner) ||
                (texture->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
                 !(texture->Desc().format==ERHIPixelFormat::Depth24 && texture->layout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL))) { error_ = "Vulkan sampled texture is not shader-readable"; return; }
            const auto sampler = samplerFor(*texture); if (!sampler) { error_ = "Vulkan sampler creation failed"; return; }
            images.push_back({sampler, texture->handles_.view, texture->layout});
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; write.dstSet = descriptor; write.dstBinding = binding.binding;
            write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &images.back(); writes.push_back(write);
        }
        vkUpdateDescriptorSets(s.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
        vkCmdBindDescriptorSets(slot.command, VK_PIPELINE_BIND_POINT_GRAPHICS, native->layout, set, 1, &descriptor, 0, nullptr);
    }
    if (!constants_.empty()) vkCmdPushConstants(device_.state_->slots[device_.state_->slot].command, native->layout,
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, static_cast<uint32_t>(constants_.size()), constants_.data());
}
void FVulkanCommandList::DrawIndexed(std::uint32_t count, std::uint32_t first) {
    Push(); if (error_.empty()) vkCmdDrawIndexed(device_.state_->slots[device_.state_->slot].command, count, 1, first, 0, 0);
}
void FVulkanCommandList::DrawIndexedInstanced(std::uint32_t count, std::uint32_t first, std::uint32_t instances) {
    Push(); if (error_.empty()) vkCmdDrawIndexed(device_.state_->slots[device_.state_->slot].command, count, instances, first, 0, 0);
}
void FVulkanCommandList::Draw(std::uint32_t count) {
    Push(); if (error_.empty()) vkCmdDraw(device_.state_->slots[device_.state_->slot].command, count, 1, 0, 0);
}
bool FVulkanCommandList::PushCompute() {
    auto* shader=dynamic_cast<FVulkanComputeShader*>(computeShader_);
    auto& s=*device_.state_;
    if (!shader || !s.begun || rendering_) { error_="Vulkan compute dispatch outside an active frame"; return false; }
    auto& slot=s.slots[s.slot];
    if (!s.whiteArray) {
        const uint8_t white[4]={255,255,255,255}; FRHITextureDesc desc;
        desc.width=desc.height=1; desc.arrayLayers=1; desc.initialData=white;
        s.whiteArray=device_.CreateTexture(desc);
        if (!s.whiteArray) { error_="Vulkan default array texture creation failed"; return false; }
    }
    if (!s.dummyStorage) {
        FRHITextureDesc desc; desc.width=desc.height=1; desc.format=ERHIPixelFormat::RGBA16F; desc.storage=true;
        s.dummyStorage=device_.CreateTexture(desc);
        if (!s.dummyStorage) { error_="Vulkan dummy storage image creation failed"; return false; }
    }
    for (const auto& item:bindings_->textures) {
        auto* texture=const_cast<FVulkanTexture*>(item.texture ? item.texture : dynamic_cast<FVulkanTexture*>((item.cube ? s.whiteCube : item.array ? s.whiteArray : s.whiteTexture).get()));
        if (!texture || !texture->IsValidFor(s.bufferOwner) || texture->Desc().cube!=item.cube || (texture->Desc().arrayLayers!=0)!=item.array) { error_="invalid Vulkan compute sampled texture"; return false; }
        const bool depth=texture->Desc().format==ERHIPixelFormat::Depth24;
        if (texture->layout!=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && !(depth && texture->layout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL))
            Transition(*texture,ERHIAccess::ShaderWrite,ERHIAccess::ShaderRead);
        if (!error_.empty()) return false;
    }
    for (const auto& item:bindings_->storageImages) {
        auto* texture=item.texture ? item.texture : dynamic_cast<FVulkanTexture*>(s.dummyStorage.get());
        if (!texture || !texture->IsValidFor(s.bufferOwner) || !texture->Desc().storage || (item.array && !item.texture)) {
            error_="invalid Vulkan compute storage image"; return false;
        }
        if (texture->layout!=VK_IMAGE_LAYOUT_GENERAL) Transition(*texture,ERHIAccess::ShaderRead,ERHIAccess::ShaderWrite);
        if (!error_.empty()) return false;
    }
    VkDescriptorSet descriptor=VK_NULL_HANDLE;
    const auto allocate=[&](VkDescriptorPool pool) {
        VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; info.descriptorPool=pool;
        info.descriptorSetCount=1; info.pSetLayouts=&shader->descriptorLayouts[3];
        return vkAllocateDescriptorSets(s.device,&info,&descriptor)==VK_SUCCESS;
    };
    bool allocated=false; for(auto pool:slot.descriptorPools) if (allocate(pool)) { allocated=true; break; }
    if (!allocated) {
        auto pool=CreateVulkanDescriptorPool(s.device); if (!pool) { error_="Vulkan compute descriptor pool creation failed"; return false; }
        slot.descriptorPools.push_back(pool); if (!allocate(pool)) { error_="Vulkan compute descriptor allocation failed"; return false; }
    }
    const size_t total=bindings_->blocks.size()+bindings_->storageBuffers.size()+bindings_->storageImages.size()+bindings_->textures.size();
    std::vector<VkDescriptorBufferInfo> buffers; buffers.reserve(total);
    std::vector<VkDescriptorImageInfo> images; images.reserve(total);
    std::vector<VkWriteDescriptorSet> writes; writes.reserve(total);
    for (const auto& block:bindings_->blocks) {
        FVulkanDevice::FState::FSlot::FUniformBlock* target=nullptr; VkDeviceSize offset=0;
        for (auto& candidate:slot.uniformBlocks) {
            const auto aligned=(candidate.used+s.uniformAlignment-1)/s.uniformAlignment*s.uniformAlignment;
            if (aligned+block.bytes.size()<=candidate.capacity) { target=&candidate; offset=aligned; break; }
        }
        if (!target) {
            FVulkanDevice::FState::FSlot::FUniformBlock created; created.capacity=(std::max)(VkDeviceSize(65536),VkDeviceSize(block.bytes.size()));
            if (!CreateNativeBuffer(*s.bufferOwner,created.capacity,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,created.handles) ||
                vkMapMemory(s.device,created.handles.memory,0,created.capacity,0,&created.mapped)!=VK_SUCCESS) {
                DestroyBuffer(s.device,created.handles); error_="Vulkan compute uniform allocation failed"; return false;
            }
            slot.uniformBlocks.push_back(created); target=&slot.uniformBlocks.back(); offset=0;
        }
        std::memcpy(static_cast<uint8_t*>(target->mapped)+offset,block.bytes.data(),block.bytes.size()); target->used=offset+block.bytes.size();
        buffers.push_back({target->handles.buffer,offset,block.bytes.size()});
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; write.dstSet=descriptor; write.dstBinding=block.binding;
        write.descriptorCount=1; write.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; write.pBufferInfo=&buffers.back(); writes.push_back(write);
    }
    for (const auto& b:bindings_->storageBuffers) {
        if (!b.buffer || !b.buffer->IsValidFor(s.bufferOwner)) { error_="missing Vulkan compute storage buffer: "+b.name; return false; }
        buffers.push_back({b.buffer->Handle(),0,b.buffer->Size()});
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; write.dstSet=descriptor; write.dstBinding=b.binding;
        write.descriptorCount=1; write.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; write.pBufferInfo=&buffers.back(); writes.push_back(write);
    }
    for (const auto& b:bindings_->storageImages) {
        const auto* texture=b.texture ? b.texture : dynamic_cast<FVulkanTexture*>(s.dummyStorage.get());
        images.push_back({VK_NULL_HANDLE,b.view ? b.view : texture->handles_.view,VK_IMAGE_LAYOUT_GENERAL});
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; write.dstSet=descriptor; write.dstBinding=b.binding;
        write.descriptorCount=1; write.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; write.pImageInfo=&images.back(); writes.push_back(write);
    }
    for (const auto& b:bindings_->textures) {
        const auto* texture=b.texture ? b.texture : dynamic_cast<FVulkanTexture*>((b.cube ? s.whiteCube : b.array ? s.whiteArray : s.whiteTexture).get());
        const auto& desc=texture->Desc();
        const auto minFilter = b.texture ? b.minFilter : desc.minFilter;
        const bool nearest=desc.format==ERHIPixelFormat::RG32UI || minFilter==ERHITextureFilter::Nearest;
        std::ostringstream key; key<<"compute:"<<(desc.format==ERHIPixelFormat::RG32UI)<<':'<<nearest<<':'<<static_cast<int>(desc.magFilter)<<':'<<static_cast<int>(minFilter)<<':'<<static_cast<int>(desc.addressU)<<':'<<static_cast<int>(desc.addressV)<<':'<<texture->anisotropy;
        auto found=s.samplers.find(key.str()); VkSampler sampler=found==s.samplers.end() ? VK_NULL_HANDLE : found->second;
        if (!sampler) {
            VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; info.minFilter=nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
            info.magFilter=(nearest || desc.magFilter==ERHITextureFilter::Nearest) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
            const bool integer=desc.format==ERHIPixelFormat::RG32UI;
            info.mipmapMode=!integer && minFilter==ERHITextureFilter::LinearMipmapLinear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
            info.minLod=0; info.maxLod=minFilter==ERHITextureFilter::LinearMipmapLinear ? VK_LOD_CLAMP_NONE : 0;
            info.anisotropyEnable=!integer && texture->anisotropy>1.0f; info.maxAnisotropy=integer ? 1.0f : texture->anisotropy;
            info.addressModeU=desc.addressU==ERHITextureAddress::Repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            info.addressModeV=desc.addressV==ERHITextureAddress::Repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; info.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            if (vkCreateSampler(s.device,&info,nullptr,&sampler)!=VK_SUCCESS) { error_="Vulkan compute sampler creation failed"; return false; }
            s.samplers.emplace(key.str(),sampler);
        }
        images.push_back({sampler,texture->handles_.view,texture->layout});
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; write.dstSet=descriptor; write.dstBinding=b.binding;
        write.descriptorCount=1; write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo=&images.back(); writes.push_back(write);
    }
    vkUpdateDescriptorSets(s.device,static_cast<uint32_t>(writes.size()),writes.data(),0,nullptr);
    vkCmdBindDescriptorSets(slot.command,VK_PIPELINE_BIND_POINT_COMPUTE,shader->layout,3,1,&descriptor,0,nullptr);
    if (!constants_.empty()) vkCmdPushConstants(slot.command,shader->layout,VK_SHADER_STAGE_COMPUTE_BIT,0,static_cast<uint32_t>(constants_.size()),constants_.data());
    return true;
}
bool FVulkanCommandList::Dispatch(std::uint32_t x,std::uint32_t y,std::uint32_t z) {
    if (!x || !y || !z) { error_="Vulkan compute dispatch dimensions must be nonzero"; return false; }
    if (!PushCompute()) return false;
    vkCmdDispatch(device_.state_->slots[device_.state_->slot].command,x,y,z); return true;
}
bool FVulkanCommandList::CheckError(const char*, std::string& error) { error = error_; return error_.empty(); }
