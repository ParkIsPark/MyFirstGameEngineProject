#include "FImGuiVulkanRenderer.h"
#include "../RHI/Vulkan/FVulkanDevice.h"
#include "../RHI/Vulkan/FVulkanTexture.h"
#include "../RHI/FRHICommandList.h"
#include "imgui.h"
#include "imgui_impl_vulkan.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <vector>

namespace {
FImGuiVulkanRenderer* activeRenderer = nullptr;
std::uint64_t ToTextureId(VkDescriptorSet set) {
    std::uint64_t id=0; static_assert(sizeof(set)<=sizeof(id), "descriptor handle must fit ImTextureID");
    std::memcpy(&id,&set,sizeof(set)); return id;
}
VkDescriptorSet ToDescriptorSet(std::uint64_t id) {
    VkDescriptorSet set=VK_NULL_HANDLE; std::memcpy(&set,&id,sizeof(set)); return set;
}
PFN_vkVoidFunction LoadVulkanFunction(const char* name, void* context) {
    const auto& info = *static_cast<const FVulkanNativeInfo*>(context);
    auto fn = vkGetInstanceProcAddr(info.instance, name);
    if (!fn && std::strcmp(name, "vkCmdBeginRenderingKHR") == 0)
        fn = vkGetInstanceProcAddr(info.instance, "vkCmdBeginRendering");
    if (!fn && std::strcmp(name, "vkCmdEndRenderingKHR") == 0)
        fn = vkGetInstanceProcAddr(info.instance, "vkCmdEndRendering");
    return fn;
}
}

struct FImGuiVulkanRenderer::FTextureState {
    FVulkanDevice* device = nullptr;
    std::uint64_t registered = 0, released = 0;
    std::map<std::uint64_t,std::uint64_t> live;
    struct FRetired { std::uint64_t texture, serial; };
    std::vector<FRetired> retired;
};

bool FImGuiVulkanRenderer::Init(FVulkanDevice& device, std::string& diagnostic) {
    if (device_) { diagnostic.clear(); return true; }
    if (activeRenderer) { diagnostic = "ImGui Vulkan renderer already active"; return false; }
    auto info = device.NativeInfo();
    if (!info.device || !info.instance || !info.physicalDevice || !info.graphicsQueue) {
        diagnostic = "ImGui Vulkan device is unavailable"; return false;
    }
    if (!info.swapchainImageCount) {
        if (!device.BeginFrame()) { diagnostic = "ImGui Vulkan swapchain is unavailable"; return false; }
        static constexpr float clear[4] = {0.f, 0.f, 0.f, 1.f};
        device.ClearAndPresent(clear);
        info = device.NativeInfo();
    }
    if (info.minImageCount < 2 || info.swapchainImageCount < info.minImageCount || info.swapchainFormat == VK_FORMAT_UNDEFINED) {
        diagnostic = "ImGui Vulkan swapchain image count or format is invalid"; return false;
    }
    if (!ImGui_ImplVulkan_LoadFunctions(LoadVulkanFunction, &info)) {
        diagnostic = "ImGui Vulkan function loading failed"; return false;
    }
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1024};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT; pool.maxSets = size.descriptorCount;
    pool.poolSizeCount = 1; pool.pPoolSizes = &size;
    if (vkCreateDescriptorPool(info.device, &pool, nullptr, &descriptorPool_) != VK_SUCCESS) {
        diagnostic = "ImGui Vulkan descriptor pool creation failed"; return false;
    }
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.magFilter=VK_FILTER_LINEAR; sampler.minFilter=VK_FILTER_LINEAR;
    sampler.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(info.device,&sampler,nullptr,&textureSampler_) != VK_SUCCESS) {
        vkDestroyDescriptorPool(info.device,descriptorPool_,nullptr); descriptorPool_=VK_NULL_HANDLE;
        diagnostic="ImGui Vulkan sampler creation failed"; return false;
    }
    colorFormat_ = info.swapchainFormat;
    ImGui_ImplVulkan_InitInfo init{};
    init.Instance=info.instance; init.PhysicalDevice=info.physicalDevice; init.Device=info.device;
    init.QueueFamily=info.queueFamily; init.Queue=info.graphicsQueue; init.DescriptorPool=descriptorPool_;
    // The backend cycles frame buffers, independently of swapchain image indices.
    // Eight slots comfortably exceed the device's two frames in flight.
    init.MinImageCount=2; init.ImageCount=(std::max)(info.swapchainImageCount,8u); init.MSAASamples=VK_SAMPLE_COUNT_1_BIT;
    init.UseDynamicRendering=true;
    init.PipelineRenderingCreateInfo.sType=VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    init.PipelineRenderingCreateInfo.colorAttachmentCount=1;
    init.PipelineRenderingCreateInfo.pColorAttachmentFormats=&colorFormat_;
    if (!ImGui_ImplVulkan_Init(&init)) {
        vkDestroySampler(info.device,textureSampler_,nullptr); textureSampler_=VK_NULL_HANDLE;
        vkDestroyDescriptorPool(info.device,descriptorPool_,nullptr); descriptorPool_=VK_NULL_HANDLE;
        diagnostic = "ImGui Vulkan backend initialization failed"; return false;
    }
    device_=&device;
    textureState_=std::make_shared<FTextureState>(); textureState_->device=&device; activeRenderer=this;
    if (!ImGui_ImplVulkan_CreateFontsTexture()) {
        diagnostic = "ImGui Vulkan font upload failed"; Shutdown(); return false;
    }
    diagnostic.clear(); return true;
}

void FImGuiVulkanRenderer::Shutdown() {
    if (!device_) return;
    device_->WaitIdle();
    activeRenderer=nullptr;
    if (textureState_) {
        textureState_->device=nullptr;
        for (const auto& item : textureState_->live) ImGui_ImplVulkan_RemoveTexture(ToDescriptorSet(item.second));
        for (const auto& item : textureState_->retired) ImGui_ImplVulkan_RemoveTexture(ToDescriptorSet(item.texture));
        textureState_->live.clear(); textureState_->retired.clear(); textureState_.reset();
    }
    ImGui_ImplVulkan_Shutdown();
    if (textureSampler_) vkDestroySampler(device_->NativeInfo().device,textureSampler_,nullptr);
    if (descriptorPool_) vkDestroyDescriptorPool(device_->NativeInfo().device,descriptorPool_,nullptr);
    descriptorPool_=VK_NULL_HANDLE; textureSampler_=VK_NULL_HANDLE; device_=nullptr; colorFormat_=VK_FORMAT_UNDEFINED;
}

void FImGuiVulkanRenderer::NewFrame() {
    if (!device_) return;
    CollectRetired();
    ImGui_ImplVulkan_NewFrame();
}

bool FImGuiVulkanRenderer::Render(ImDrawData* drawData, FVulkanDevice& device) {
    auto* target=device.BackbufferTexture();
    return target && RenderToTarget(drawData,device,*target);
}
bool FImGuiVulkanRenderer::RenderToTarget(ImDrawData* drawData, FVulkanDevice& device, FRHITexture& target) {
    if (!drawData || &device != device_) return false;
    auto command=device.CurrentFrameCommandBuffer();
    if (!command) return false;
    auto list=device.CreateCommandList();
    FRHIRenderPassDesc pass; pass.width=target.Desc().width; pass.height=target.Desc().height;
    FRHIColorAttachment color; color.texture=&target; color.load=ERHILoadOp::Load; color.store=ERHIStoreOp::Store;
    pass.colors.push_back(color); list->BeginRenderPass(pass);
    std::string error;
    if (!list->CheckError("ImGui Vulkan begin",error)) return false;
    ImGui_ImplVulkan_RenderDrawData(drawData,command);
    list->EndRenderPass();
    const bool ok=list->CheckError("ImGui Vulkan end",error);
    device.InvalidateCachedCommandState();
    return ok;
}

FImGuiVulkanRenderer* FImGuiVulkanRenderer::ActiveFor(FVulkanDevice& device) {
    return activeRenderer && activeRenderer->device_ == &device ? activeRenderer : nullptr;
}
std::uint64_t FImGuiVulkanRenderer::RegisterTexture(FRHITexture& texture) {
    if (!device_ || !textureState_) return 0;
    auto* native=dynamic_cast<FVulkanTexture*>(&texture);
    if (!native || !native->handles_.view || !texture.Desc().shaderResource) return 0;
    const auto found=textureState_->live.find(texture.ResourceId());
    if (found != textureState_->live.end()) return found->second;
    const auto descriptor=ImGui_ImplVulkan_AddTexture(textureSampler_,native->handles_.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (!descriptor) return 0;
    const auto id=ToTextureId(descriptor); textureState_->live.emplace(texture.ResourceId(),id); ++textureState_->registered;
    std::weak_ptr<FTextureState> weak=textureState_;
    texture.OnDestroy([weak](std::uint64_t resource) {
        const auto state=weak.lock();
        if (!state || !state->device) return;
        const auto it=state->live.find(resource);
        if (it == state->live.end()) return;
        state->retired.push_back({it->second,state->device->CurrentFrameRetireSerial()});
        state->live.erase(it);
    });
    return id;
}
void FImGuiVulkanRenderer::ReleaseTexture(std::uint64_t id, std::uint64_t retireSerial) {
    if (!textureState_ || !id) return;
    for (auto it=textureState_->live.begin(); it!=textureState_->live.end(); ++it) {
        if (it->second == id) { textureState_->live.erase(it); textureState_->retired.push_back({id,retireSerial}); return; }
    }
}
void FImGuiVulkanRenderer::CollectRetired() {
    if (!device_ || !textureState_) return;
    const auto complete=device_->CompletedFrameSerial();
    auto& retired=textureState_->retired;
    retired.erase(std::remove_if(retired.begin(),retired.end(),[this,complete](const FTextureState::FRetired& item) {
        if (item.serial > complete) return false;
        ImGui_ImplVulkan_RemoveTexture(ToDescriptorSet(item.texture)); ++textureState_->released; return true;
    }),retired.end());
}
FImGuiTextureStats FImGuiVulkanRenderer::TextureStats() const {
    if (!textureState_) return {};
    return {textureState_->registered,textureState_->released,textureState_->live.size(),textureState_->retired.size()};
}
