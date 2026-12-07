#include "FVulkanDevice.h"
#include "FVulkanShader.h"
#include "VulkanInclude.h"
#include "FConsoleManager.h"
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
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace {
struct FBufferHandles { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; };
struct FImageHandles { VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; };
struct FBufferOwner {
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    uint64_t generation = 0;
    struct FRetired { FBufferHandles handles; uint64_t afterSerial; };
    std::vector<FRetired> retired;
    std::vector<FBufferHandles> live;
    uint64_t submittedSerial = 0;
    uint32_t pendingUploads = 0;
    bool frameActive = false;
    uint64_t releaseCount = 0;
};
class FVulkanBuffer final : public FRHIBuffer {
public:
    FVulkanBuffer(std::size_t size, std::shared_ptr<FBufferOwner> owner, FBufferHandles handles)
        : FRHIBuffer(size), owner_(std::move(owner)), handles_(handles), generation_(owner_->generation) {}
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
private:
    std::shared_ptr<FBufferOwner> owner_;
    FBufferHandles handles_;
    uint64_t generation_;
};
class FVulkanGraphicsPipeline final : public FRHIGraphicsPipeline {
public:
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
}

struct FVulkanDevice::FState {
    GLFWwindow* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::shared_ptr<FBufferOwner> bufferOwner = std::make_shared<FBufferOwner>();
    VkPipelineCache pipelineCache = VK_NULL_HANDLE;
    std::map<std::string, std::unique_ptr<FVulkanGraphicsPipeline>> pipelines;
    uint64_t generation = 0;
    uint32_t lastDrainedMessages = 0;
    struct FUpload { FBufferHandles staging; VkBuffer destination = VK_NULL_HANDLE; VkDeviceSize bytes = 0; };
    std::vector<FUpload> pendingUploads;
    uint32_t family = 0;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkSemaphore> renderDone;
    std::vector<FImageHandles> offscreenColors, offscreenDepths;
    bool offscreenRendered = false;
    struct FSlot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer command = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
        VkBuffer readback = VK_NULL_HANDLE;
        VkDeviceMemory readbackMemory = VK_NULL_HANDLE;
        std::vector<FBufferHandles> staged;
        uint64_t serial = 0;
    } slots[2];
    uint64_t completedSerial = 0;
    uint32_t slot = 0, image = 0;
    bool resize = true, begun = false;
    bool canCapture = false, hasPresented = false;
    bool canCopyToSwapchain = false;
    bool captureRequested = false;
    uint32_t lastSlot = 0;
    int requestedWidth = 0, requestedHeight = 0;
    std::atomic<uint32_t> validationMessages{0};
    std::atomic<uint32_t> minimizedFrames{0};
#ifdef _DEBUG
    bool injectReadbackFailure = false, awaitingRecovery = false;
    uint32_t frameAttempts = 0, failureAttempt = 0;
#endif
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
void DestroyImage(VkDevice device, FImageHandles image) {
    if (image.view) vkDestroyImageView(device, image.view, nullptr);
    if (image.image) vkDestroyImage(device, image.image, nullptr);
    if (image.memory) vkFreeMemory(device, image.memory, nullptr);
}
bool CreateNativeImage(FBufferOwner& owner, VkExtent2D extent, VkFormat format, VkImageUsageFlags usage,
                       VkImageAspectFlags aspect, FImageHandles& out) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format; info.extent = {extent.width, extent.height, 1}; info.mipLevels = info.arrayLayers = 1;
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
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; view.image = out.image; view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format; view.subresourceRange = {aspect, 0, 1, 0, 1};
    if (vkCreateImageView(owner.device, &view, nullptr, &out.view) != VK_SUCCESS) { DestroyImage(owner.device, out); out = {}; return false; }
    return true;
}
}

FVulkanDevice::FVulkanDevice() : state_(std::make_unique<FState>()) {}
FVulkanDevice::~FVulkanDevice() { Shutdown(); }
glm::mat4 FVulkanDevice::ClipSpaceCorrection() const {
    glm::mat4 correction(1.0f);
    correction[0][0] = -1.0f; correction[1][1] = -1.0f;
    correction[2][2] = 0.5f; correction[3][2] = -0.5f; correction[3][3] = -1.0f;
    return correction;
}
std::unique_ptr<FRHITexture> FVulkanDevice::CreateTexture(const FRHITextureDesc&) {
    std::cerr << "[Vulkan] RHI texture creation is unavailable until V3\n"; return nullptr;
}
bool FVulkanDevice::UpdateTextureAnisotropy(FRHITexture&, float) {
    std::cerr << "[Vulkan] texture anisotropy is unavailable until V3\n"; return false;
}
bool FVulkanDevice::DrainErrors() {
    const auto current = state_->validationMessages.load();
    const bool clean = current == state_->lastDrainedMessages;
    state_->lastDrainedMessages = current; return clean;
}
void FVulkanDevice::GeometryLimits(int& uniforms, int& textures) const {
    if (!state_->physical) { uniforms = textures = 0; return; }
    VkPhysicalDeviceProperties properties{}; vkGetPhysicalDeviceProperties(state_->physical, &properties);
    uniforms = static_cast<int>(properties.limits.maxPushConstantsSize / 4);
    textures = static_cast<int>(properties.limits.maxPerStageDescriptorSamplers);
}
std::uint64_t FVulkanDevice::ContextGeneration() const { return state_->generation; }
std::unique_ptr<FRHIBuffer> FVulkanDevice::CreateBuffer(ERHIBufferUsage usage, const void* data, std::size_t bytes) {
    auto& s = *state_; if (!s.device || !bytes) return nullptr;
    VkBufferUsageFlags flags = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    flags |= usage == ERHIBufferUsage::Index ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT : VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    FBufferHandles destination{};
    if (!CreateNativeBuffer(*s.bufferOwner, bytes, flags, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, destination)) return nullptr;
    auto result = std::make_unique<FVulkanBuffer>(bytes, s.bufferOwner, destination);
    s.bufferOwner->live.push_back(destination);
    if (data && !UpdateBuffer(*result, data, bytes)) return nullptr;
    return result;
}
bool FVulkanDevice::UpdateBuffer(FRHIBuffer& buffer, const void* data, std::size_t bytes) {
    auto& s = *state_; auto* native = dynamic_cast<FVulkanBuffer*>(&buffer);
    if (!s.device || !native || !native->IsValidFor(s.bufferOwner) || !data || !bytes || bytes > buffer.Size()) return false;
    FBufferHandles staging{};
    if (!CreateNativeBuffer(*s.bufferOwner, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, staging)) return false;
    void* mapped = nullptr;
    if (vkMapMemory(s.device, staging.memory, 0, bytes, 0, &mapped) != VK_SUCCESS) { DestroyBuffer(s.device, staging); return false; }
    std::memcpy(mapped, data, bytes); vkUnmapMemory(s.device, staging.memory);
    s.pendingUploads.push_back({staging, native->Handle(), static_cast<VkDeviceSize>(bytes)});
    ++s.bufferOwner->pendingUploads; return true;
}
FRHIGraphicsPipeline* FVulkanDevice::GetOrCreatePipeline(const FRHIGraphicsPipelineDesc& desc, std::string& error) {
    auto& s = *state_;
    if (!s.device || !desc.shaderName || !*desc.shaderName) { error = "Vulkan pipeline requires shaderName and an initialized device"; return nullptr; }
    std::ostringstream key;
    key << desc.shaderName << ':' << desc.permutationId << ':' << desc.vertexLayout.stride << ':' << desc.instanceLayout.stride
        << ':' << desc.depthTest << ':' << desc.depthWrite << ':' << desc.blend << ':' << static_cast<int>(desc.depthCompare)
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
    VkShaderModule stages[2]{};
    auto makeModule = [&](const std::vector<uint32_t>& words, VkShaderModule& module) {
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = words.size() * sizeof(uint32_t); info.pCode = words.data();
        return vkCreateShaderModule(s.device, &info, nullptr, &module) == VK_SUCCESS;
    };
    if (!makeModule(shader.vertexWords, stages[0]) || !makeModule(shader.fragmentWords, stages[1])) {
        if (stages[0]) vkDestroyShaderModule(s.device, stages[0], nullptr);
        error = "Vulkan shader module creation failed"; return nullptr;
    }
    auto pipeline = std::make_unique<FVulkanGraphicsPipeline>(); pipeline->device = s.device; pipeline->reflection = shader.reflection;
    uint32_t setCount = 0;
    for (const auto& binding : shader.reflection.bindings) setCount = (std::max)(setCount, binding.set + 1);
    for (uint32_t set = 0; set < setCount; ++set) {
        std::vector<VkDescriptorSetLayoutBinding> setBindings;
        for (const auto& binding : shader.reflection.bindings) if (binding.set == set) {
            VkDescriptorSetLayoutBinding item{}; item.binding = binding.binding;
            item.descriptorType = static_cast<VkDescriptorType>(binding.descriptorType); item.descriptorCount = binding.count;
            item.stageFlags = set == 0 ? VK_SHADER_STAGE_VERTEX_BIT : set == 1 ? VK_SHADER_STAGE_FRAGMENT_BIT :
                              set == 2 ? VK_SHADER_STAGE_GEOMETRY_BIT : VK_SHADER_STAGE_COMPUTE_BIT;
            setBindings.push_back(item);
        }
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = static_cast<uint32_t>(setBindings.size()); setInfo.pBindings = setBindings.data();
        VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
        if (vkCreateDescriptorSetLayout(s.device, &setInfo, nullptr, &setLayout) != VK_SUCCESS) {
            vkDestroyShaderModule(s.device, stages[0], nullptr); vkDestroyShaderModule(s.device, stages[1], nullptr);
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
        vkDestroyShaderModule(s.device, stages[0], nullptr); vkDestroyShaderModule(s.device, stages[1], nullptr);
        error = "Vulkan pipeline layout creation failed"; return nullptr;
    }
    VkPipelineShaderStageCreateInfo stageInfo[2]{};
    for (int i = 0; i < 2; ++i) { stageInfo[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; stageInfo[i].module = stages[i]; stageInfo[i].pName = "main"; }
    stageInfo[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stageInfo[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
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
            if (format == VK_FORMAT_UNDEFINED || a.divisor > 1) return false;
            attributes.push_back({a.location, binding, format, static_cast<uint32_t>(a.offset)});
        }
        return true;
    };
    if (!appendLayout(desc.vertexLayout, 0, VK_VERTEX_INPUT_RATE_VERTEX) || !appendLayout(desc.instanceLayout, 1, VK_VERTEX_INPUT_RATE_INSTANCE)) {
        vkDestroyShaderModule(s.device, stages[0], nullptr); vkDestroyShaderModule(s.device, stages[1], nullptr);
        error = "unsupported Vulkan vertex attribute"; return nullptr;
    }
    VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vertex.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size()); vertex.pVertexBindingDescriptions = bindings.data();
    vertex.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size()); vertex.pVertexAttributeDescriptions = attributes.data();
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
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
        blend[i].blendEnable = desc.blend;
        blend[i].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA; blend[i].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; blend[i].colorBlendOp = VK_BLEND_OP_ADD;
        blend[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE; blend[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; blend[i].alphaBlendOp = VK_BLEND_OP_ADD;
        blend[i].colorWriteMask = desc.colorWriteMask[i];
        colorFormats.push_back(desc.colorFormats[i] == ERHIPixelFormat::SRGBA8 ? VK_FORMAT_B8G8R8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM);
    }
    VkPipelineColorBlendStateCreateInfo color{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; color.attachmentCount = static_cast<uint32_t>(blend.size()); color.pAttachments = blend.data();
    const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dynamic.dynamicStateCount = 3; dynamic.pDynamicStates = dynamicStates;
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = static_cast<uint32_t>(colorFormats.size()); rendering.pColorAttachmentFormats = colorFormats.data();
    rendering.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; info.pNext = &rendering;
    info.stageCount = 2; info.pStages = stageInfo; info.pVertexInputState = &vertex; info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport; info.pRasterizationState = &raster; info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth; info.pColorBlendState = &color; info.pDynamicState = &dynamic; info.layout = pipeline->layout;
    VkResult result = vkCreateGraphicsPipelines(s.device, s.pipelineCache, 1, &info, nullptr, &pipeline->pipeline);
    vkDestroyShaderModule(s.device, stages[0], nullptr); vkDestroyShaderModule(s.device, stages[1], nullptr);
    if (result != VK_SUCCESS) { error = "Vulkan graphics pipeline creation failed"; return nullptr; }
    auto* output = pipeline.get(); s.pipelines.emplace(key.str(), std::move(pipeline)); error.clear(); return output;
}
bool FVulkanDevice::Initialize(GLFWwindow* window, bool enableValidation, std::string& error) {
    auto& s = *state_; s.window = window;
    for (int i = 1; i < __argc; ++i)
        if (std::string(__argv[i]).rfind("--vk-capture=", 0) == 0) s.captureRequested = true;
#ifdef _DEBUG
    for (int i = 1; i < __argc; ++i)
        if (std::string(__argv[i]) == "--vulkan-fail-readback-once") s.injectReadbackFailure = true;
#endif
    uint32_t extensionCount = 0;
    const char** required = glfwGetRequiredInstanceExtensions(&extensionCount);
    if (!required) { error = "GLFW supplied no Vulkan extensions"; return false; }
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
    if (vkCreateInstance(&create, nullptr, &s.instance) != VK_SUCCESS) { error = "vkCreateInstance failed"; return false; }
    volkLoadInstance(s.instance);
    if (validation) {
        VkDebugUtilsMessengerCreateInfoEXT debug{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        debug.pfnUserCallback = ValidationCallback; debug.pUserData = &s.validationMessages;
        if (vkCreateDebugUtilsMessengerEXT(s.instance, &debug, nullptr, &s.messenger) != VK_SUCCESS) { error = "debug messenger creation failed"; return false; }
    }
    if (glfwCreateWindowSurface(s.instance, window, nullptr, &s.surface) != VK_SUCCESS) { error = "window surface creation failed"; return false; }
    uint32_t physicalCount = 0; vkEnumeratePhysicalDevices(s.instance, &physicalCount, nullptr);
    std::vector<VkPhysicalDevice> physicals(physicalCount); vkEnumeratePhysicalDevices(s.instance, &physicalCount, physicals.data());
    auto* overrideVar = FConsoleManager::Get().FindConsoleVariable("r.Vulkan.Device");
    const std::string overrideName = overrideVar ? overrideVar->GetString() : "";
    int bestScore = -1;
    for (VkPhysicalDevice physical : physicals) {
        VkPhysicalDeviceProperties props{}; vkGetPhysicalDeviceProperties(physical, &props);
        if (overrideName.empty() && props.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU &&
            props.deviceType != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) continue;
        if (props.apiVersion < VK_API_VERSION_1_3 || (!overrideName.empty() && std::string(props.deviceName).find(overrideName) == std::string::npos) ||
            !HasDeviceExtension(physical, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;
        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; features.pNext = &f13;
        vkGetPhysicalDeviceFeatures2(physical, &features);
        if (!f13.dynamicRendering || !f13.synchronization2) continue;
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
    if (!s.physical) { error = "no Vulkan 1.3 graphics/present device matching requirements"; return false; }
    VkPhysicalDeviceProperties props{}; vkGetPhysicalDeviceProperties(s.physical, &props);
    std::cout << "[Vulkan] device=" << props.deviceName << " api=" << VK_VERSION_MAJOR(props.apiVersion) << '.'
              << VK_VERSION_MINOR(props.apiVersion) << '.' << VK_VERSION_PATCH(props.apiVersion)
              << " driver=" << props.driverVersion << " queue=" << s.family << '\n';
    float priority = 1.0f; VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueFamilyIndex = s.family; queue.queueCount = 1; queue.pQueuePriorities = &priority;
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.dynamicRendering = VK_TRUE; f13.synchronization2 = VK_TRUE;
    const char* swapchainExt = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; dc.pNext = &f13; dc.queueCreateInfoCount = 1; dc.pQueueCreateInfos = &queue;
    dc.enabledExtensionCount = 1; dc.ppEnabledExtensionNames = &swapchainExt;
    if (vkCreateDevice(s.physical, &dc, nullptr, &s.device) != VK_SUCCESS) { error = "vkCreateDevice failed"; return false; }
    volkLoadDevice(s.device); vkGetDeviceQueue(s.device, s.family, 0, &s.queue);
    s.bufferOwner->device = s.device; s.bufferOwner->physical = s.physical;
    static std::atomic<uint64_t> nextGeneration{0}; s.generation = ++nextGeneration; s.bufferOwner->generation = s.generation;
    std::vector<char> savedCache;
    { std::ifstream in("Saved/VulkanPipelineCache.bin", std::ios::binary | std::ios::ate);
      if (in) { auto size = in.tellg(); if (size > 0) { savedCache.resize(static_cast<size_t>(size)); in.seekg(0); in.read(savedCache.data(), size); } } }
    VkPipelineCacheCreateInfo cache{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    cache.initialDataSize = savedCache.size(); cache.pInitialData = savedCache.empty() ? nullptr : savedCache.data();
    VkResult cacheResult = vkCreatePipelineCache(s.device, &cache, nullptr, &s.pipelineCache);
    const bool cacheLoaded = cacheResult == VK_SUCCESS && !savedCache.empty();
    if (cacheResult != VK_SUCCESS) {
        cache.initialDataSize = 0; cache.pInitialData = nullptr;
        if (vkCreatePipelineCache(s.device, &cache, nullptr, &s.pipelineCache) != VK_SUCCESS) { error = "pipeline cache creation failed"; return false; }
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
        if (vkCreateCommandPool(s.device, &pool, nullptr, &slot.pool) != VK_SUCCESS) { error = "command pool failed"; return false; }
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; alloc.commandPool = slot.pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; alloc.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(s.device, &alloc, &slot.command) != VK_SUCCESS) { error = "command buffer failed"; return false; }
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (vkCreateFence(s.device, &fence, nullptr, &slot.fence) != VK_SUCCESS ||
            vkCreateSemaphore(s.device, &semaphore, nullptr, &slot.acquired) != VK_SUCCESS) { error = "frame sync creation failed"; return false; }
    }
    return true;
}
void FVulkanDevice::WaitIdle() { if (state_->device) vkDeviceWaitIdle(state_->device); }
void FVulkanDevice::Shutdown() {
    auto& s = *state_;
    if (s.device) {
        vkDeviceWaitIdle(s.device);
        if (s.pipelineCache) {
            size_t bytes = 0;
            if (vkGetPipelineCacheData(s.device, s.pipelineCache, &bytes, nullptr) == VK_SUCCESS && bytes) {
                std::vector<char> data(bytes);
                if (vkGetPipelineCacheData(s.device, s.pipelineCache, &bytes, data.data()) == VK_SUCCESS) {
                    std::error_code ec; std::filesystem::create_directories("Saved", ec);
                    std::ofstream out("Saved/VulkanPipelineCache.bin", std::ios::binary | std::ios::trunc); out.write(data.data(), bytes);
                }
            }
        }
        s.pipelines.clear();
        if (s.pipelineCache) vkDestroyPipelineCache(s.device, s.pipelineCache, nullptr);
        s.pipelineCache = VK_NULL_HANDLE;
        for (auto& upload : s.pendingUploads) DestroyBuffer(s.device, upload.staging);
        s.pendingUploads.clear();
        for (auto retired : s.bufferOwner->retired) DestroyBuffer(s.device, retired.handles);
        s.bufferOwner->retired.clear();
        for (auto handles : s.bufferOwner->live) DestroyBuffer(s.device, handles);
        s.bufferOwner->live.clear();
        for (auto image : s.offscreenColors) DestroyImage(s.device, image);
        for (auto image : s.offscreenDepths) DestroyImage(s.device, image);
        s.offscreenColors.clear(); s.offscreenDepths.clear();
        for (auto sem : s.renderDone) vkDestroySemaphore(s.device, sem, nullptr);
        for (auto view : s.views) vkDestroyImageView(s.device, view, nullptr);
        if (s.swapchain) vkDestroySwapchainKHR(s.device, s.swapchain, nullptr);
        s.renderDone.clear(); s.views.clear(); s.images.clear(); s.swapchain = VK_NULL_HANDLE;
        for (auto& slot : s.slots) {
            for (auto handles : slot.staged) DestroyBuffer(s.device, handles);
            slot.staged.clear();
            if (slot.readback) vkDestroyBuffer(s.device, slot.readback, nullptr);
            if (slot.readbackMemory) vkFreeMemory(s.device, slot.readbackMemory, nullptr);
            if (slot.acquired) vkDestroySemaphore(s.device, slot.acquired, nullptr);
            if (slot.fence) vkDestroyFence(s.device, slot.fence, nullptr);
            if (slot.pool) vkDestroyCommandPool(s.device, slot.pool, nullptr);
            slot = FState::FSlot{};
        }
        s.bufferOwner->device = VK_NULL_HANDLE;
        vkDestroyDevice(s.device, nullptr); s.device = VK_NULL_HANDLE;
    }
    if (s.surface) vkDestroySurfaceKHR(s.instance, s.surface, nullptr);
    if (s.messenger) vkDestroyDebugUtilsMessengerEXT(s.instance, s.messenger, nullptr);
    if (s.instance) vkDestroyInstance(s.instance, nullptr);
    s.surface = VK_NULL_HANDLE; s.messenger = VK_NULL_HANDLE; s.instance = VK_NULL_HANDLE;
    s.physical = VK_NULL_HANDLE; s.queue = VK_NULL_HANDLE; s.resize = true; s.begun = false;
    s.hasPresented = false; s.canCapture = false; s.offscreenRendered = false; s.slot = 0;
    s.completedSerial = 0; s.bufferOwner->submittedSerial = 0; s.bufferOwner->pendingUploads = 0; s.bufferOwner->frameActive = false;
}
void FVulkanDevice::RequestResize(int width, int height) {
    state_->requestedWidth = width; state_->requestedHeight = height; state_->resize = true;
}
uint32_t FVulkanDevice::ValidationMessageCount() const { return state_->validationMessages.load(); }
uint32_t FVulkanDevice::MinimizedFrameCount() const { return state_->minimizedFrames.load(); }
uint64_t FVulkanDevice::RetiredBufferReleaseCount() const { return state_->bufferOwner->releaseCount; }
bool FVulkanDevice::BeginFrame() {
    auto& s = *state_;
#ifdef _DEBUG
    ++s.frameAttempts;
#endif
    if (!s.device) return false;
    if (s.requestedWidth <= 0 || s.requestedHeight <= 0) { ++s.minimizedFrames; return false; }
    if (s.resize) {
        vkDeviceWaitIdle(s.device);
        VkSurfaceCapabilitiesKHR caps{}; vkGetPhysicalDeviceSurfaceCapabilitiesKHR(s.physical, s.surface, &caps);
        uint32_t count = 0; vkGetPhysicalDeviceSurfaceFormatsKHR(s.physical, s.surface, &count, nullptr);
        if (!count) return false;
        std::vector<VkSurfaceFormatKHR> formats(count); vkGetPhysicalDeviceSurfaceFormatsKHR(s.physical, s.surface, &count, formats.data());
        VkSurfaceFormatKHR chosen = formats.front();
        for (const auto& f : formats) if (f.format == VK_FORMAT_B8G8R8A8_SRGB && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { chosen = f; break; }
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
        ci.clipped = s.captureRequested ? VK_FALSE : VK_TRUE;
        const VkSwapchainKHR oldSwapchain = s.swapchain;
        ci.oldSwapchain = oldSwapchain;
        VkSwapchainKHR newSwapchain = VK_NULL_HANDLE;
        const VkResult created = vkCreateSwapchainKHR(s.device, &ci, nullptr, &newSwapchain);
        for (auto sem : s.renderDone) vkDestroySemaphore(s.device, sem, nullptr);
        for (auto view : s.views) vkDestroyImageView(s.device, view, nullptr);
        for (auto image : s.offscreenColors) DestroyImage(s.device, image);
        for (auto image : s.offscreenDepths) DestroyImage(s.device, image);
        s.offscreenColors.clear(); s.offscreenDepths.clear();
        s.renderDone.clear(); s.views.clear(); s.images.clear();
        if (oldSwapchain) vkDestroySwapchainKHR(s.device, oldSwapchain, nullptr);
        s.swapchain = VK_NULL_HANDLE; s.hasPresented = false;
        if (created != VK_SUCCESS) return false;
        s.swapchain = newSwapchain; s.format = chosen.format; s.extent = extent;
        s.canCapture = s.captureRequested && (ci.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
        s.canCopyToSwapchain = (ci.imageUsage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0;
        s.hasPresented = false;
        for (auto& slot : s.slots) {
            if (slot.readback) vkDestroyBuffer(s.device, slot.readback, nullptr);
            if (slot.readbackMemory) vkFreeMemory(s.device, slot.readbackMemory, nullptr);
            slot.readback = VK_NULL_HANDLE; slot.readbackMemory = VK_NULL_HANDLE;
            if (!s.canCapture) continue;
            VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            buffer.size = static_cast<VkDeviceSize>(extent.width) * extent.height * 4;
            buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            if (vkCreateBuffer(s.device, &buffer, nullptr, &slot.readback) != VK_SUCCESS) return false;
#ifdef _DEBUG
            if (oldSwapchain && s.injectReadbackFailure) {
                s.injectReadbackFailure = false; s.awaitingRecovery = true; s.failureAttempt = s.frameAttempts;
                std::cout << "[Vulkan test] injected readback allocation failure\n";
                return false;
            }
#endif
            VkMemoryRequirements req{}; vkGetBufferMemoryRequirements(s.device, slot.readback, &req);
            VkPhysicalDeviceMemoryProperties memory{}; vkGetPhysicalDeviceMemoryProperties(s.physical, &memory);
            uint32_t type = memory.memoryTypeCount;
            for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
                const auto flags = memory.memoryTypes[i].propertyFlags;
                if ((req.memoryTypeBits & (1u << i)) && (flags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
                    (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) { type = i; break; }
            }
            if (type == memory.memoryTypeCount) return false;
            VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; allocate.allocationSize = req.size; allocate.memoryTypeIndex = type;
            if (vkAllocateMemory(s.device, &allocate, nullptr, &slot.readbackMemory) != VK_SUCCESS ||
                vkBindBufferMemory(s.device, slot.readback, slot.readbackMemory, 0) != VK_SUCCESS) return false;
        }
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
        }
        std::cout << "[Vulkan] swapchain " << extent.width << 'x' << extent.height << " format=" << s.format << " present=FIFO\n";
        s.resize = false;
    }
    auto& slot = s.slots[s.slot];
    if (vkWaitForFences(s.device, 1, &slot.fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) return false;
    s.completedSerial = (std::max)(s.completedSerial, slot.serial);
    for (auto handles : slot.staged) DestroyBuffer(s.device, handles);
    slot.staged.clear();
    auto& retired = s.bufferOwner->retired;
    retired.erase(std::remove_if(retired.begin(), retired.end(), [&](const FBufferOwner::FRetired& entry) {
        if (entry.afterSerial > s.completedSerial) return false;
        DestroyBuffer(s.device, entry.handles); ++s.bufferOwner->releaseCount; return true;
    }), retired.end());
    VkResult acquired = vkAcquireNextImageKHR(s.device, s.swapchain, UINT64_MAX, slot.acquired, VK_NULL_HANDLE, &s.image);
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) { s.resize = true; return false; }
    if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) return false;
    if (acquired == VK_SUBOPTIMAL_KHR) s.resize = true;
    if (vkResetFences(s.device, 1, &slot.fence) != VK_SUCCESS || vkResetCommandPool(s.device, slot.pool, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(slot.command, &begin) != VK_SUCCESS) return false;
    s.bufferOwner->frameActive = true;
    for (const auto& upload : s.pendingUploads) {
        VkBufferCopy copy{0, 0, upload.bytes};
        vkCmdCopyBuffer(slot.command, upload.staging.buffer, upload.destination, 1, &copy);
        VkBufferMemoryBarrier2 bufferBarrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
        bufferBarrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; bufferBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        bufferBarrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
        bufferBarrier.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT;
        bufferBarrier.srcQueueFamilyIndex = bufferBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bufferBarrier.buffer = upload.destination; bufferBarrier.size = upload.bytes;
        VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dependency.bufferMemoryBarrierCount = 1; dependency.pBufferMemoryBarriers = &bufferBarrier;
        vkCmdPipelineBarrier2(slot.command, &dependency);
        slot.staged.push_back(upload.staging);
    }
    s.pendingUploads.clear();
    s.bufferOwner->pendingUploads = 0;
    s.begun = true; s.offscreenRendered = false;
#ifdef _DEBUG
    if (s.awaitingRecovery) {
        std::cout << "[Vulkan test] next-frame-recovered=" << (s.frameAttempts == s.failureAttempt + 1 ? 1 : 0) << '\n';
        s.awaitingRecovery = false;
    }
#endif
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
    PresentRendered();
}
void FVulkanDevice::PresentRendered() {
    auto& s = *state_; if (!s.begun) return;
    auto& slot = s.slots[s.slot];
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = s.images[s.image]; barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dep.imageMemoryBarrierCount = 1; dep.pImageMemoryBarriers = &barrier;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT; barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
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
    if (s.canCapture) {
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; vkCmdPipelineBarrier2(slot.command, &dep);
        VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {s.extent.width, s.extent.height, 1};
        vkCmdCopyImageToBuffer(slot.command, s.images[s.image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, slot.readback, 1, &copy);
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    }
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_NONE; barrier.dstAccessMask = 0;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier2(slot.command, &dep); vkEndCommandBuffer(slot.command);
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.waitSemaphoreCount = 1; submit.pWaitSemaphores = &slot.acquired;
    submit.pWaitDstStageMask = &waitStage; submit.commandBufferCount = 1; submit.pCommandBuffers = &slot.command;
    submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &s.renderDone[s.image];
    if (vkQueueSubmit(s.queue, 1, &submit, slot.fence) == VK_SUCCESS) {
        slot.serial = ++s.bufferOwner->submittedSerial;
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR}; present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &s.renderDone[s.image]; present.swapchainCount = 1; present.pSwapchains = &s.swapchain; present.pImageIndices = &s.image;
        VkResult result = vkQueuePresentKHR(s.queue, &present);
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) { s.lastSlot = s.slot; s.hasPresented = true; }
        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) s.resize = true;
    }
    s.bufferOwner->frameActive = false;
    s.begun = false; s.slot = (s.slot + 1) % 2;
}
bool FVulkanDevice::CaptureLastPresented(const std::string& path, std::string& error) {
    auto& s = *state_;
    if (!s.canCapture || !s.hasPresented) { error = "swapchain capture unavailable"; return false; }
    if (s.format != VK_FORMAT_B8G8R8A8_SRGB && s.format != VK_FORMAT_B8G8R8A8_UNORM &&
        s.format != VK_FORMAT_R8G8B8A8_SRGB && s.format != VK_FORMAT_R8G8B8A8_UNORM) { error = "unsupported capture format"; return false; }
    auto& slot = s.slots[s.lastSlot];
    if (vkWaitForFences(s.device, 1, &slot.fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) { error = "capture fence failed"; return false; }
    const size_t size = static_cast<size_t>(s.extent.width) * s.extent.height * 4;
    void* mapped = nullptr;
    if (vkMapMemory(s.device, slot.readbackMemory, 0, size, 0, &mapped) != VK_SUCCESS) { error = "capture map failed"; return false; }
    std::vector<unsigned char> pixels(static_cast<unsigned char*>(mapped), static_cast<unsigned char*>(mapped) + size);
    vkUnmapMemory(s.device, slot.readbackMemory);
    if (s.format == VK_FORMAT_B8G8R8A8_SRGB || s.format == VK_FORMAT_B8G8R8A8_UNORM)
        for (size_t i = 0; i < size; i += 4) std::swap(pixels[i], pixels[i + 2]);
    if (!stbi_write_png(path.c_str(), static_cast<int>(s.extent.width), static_cast<int>(s.extent.height), 4,
                        pixels.data(), static_cast<int>(s.extent.width * 4))) {
        error = "PNG encoding failed"; return false;
    }
    return true;
}

FVulkanCommandList::FVulkanCommandList(FVulkanDevice& device) : device_(device) {
    if (!device_.state_->begun) error_ = "Vulkan command list requires an active frame";
}
FVulkanCommandList::~FVulkanCommandList() { if (rendering_) EndRenderPass(); }
void FVulkanCommandList::BeginRenderPass(const FRHIRenderPassDesc& desc) {
    auto& s = *device_.state_;
    if (!s.begun || rendering_ || !s.canCopyToSwapchain || desc.depth.texture || (!desc.colors.empty() && desc.colors[0].texture)) {
        error_ = "unsupported Vulkan render pass attachment"; return;
    }
    auto command = s.slots[s.slot].command;
    if (s.offscreenColors.empty()) { s.offscreenColors.resize(s.images.size()); s.offscreenDepths.resize(s.images.size()); }
    auto& colorTarget = s.offscreenColors[s.image]; auto& depthTarget = s.offscreenDepths[s.image];
    if (!colorTarget.image && !CreateNativeImage(*s.bufferOwner, s.extent, s.format,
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
    barriers[1].newLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL; barriers[1].image = depthTarget.image;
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
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL; depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE; depth.clearValue.depthStencil = {desc.depth.clearDepth, 0};
    info.pDepthAttachment = &depth;
    vkCmdBeginRendering(command, &info);
    vkCmdSetCullMode(command, VK_CULL_MODE_NONE);
    VkViewport viewport{0.0f, static_cast<float>(s.extent.height), static_cast<float>(s.extent.width), -static_cast<float>(s.extent.height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, s.extent}; vkCmdSetViewport(command, 0, 1, &viewport); vkCmdSetScissor(command, 0, 1, &scissor);
    rendering_ = true;
}
void FVulkanCommandList::EndRenderPass() {
    if (!rendering_) { error_ = "Vulkan render pass is not active"; return; }
    vkCmdEndRendering(device_.state_->slots[device_.state_->slot].command); rendering_ = false; device_.state_->offscreenRendered = true;
}
void FVulkanCommandList::SetPipeline(FRHIGraphicsPipeline& pipeline) {
    auto* native = dynamic_cast<FVulkanGraphicsPipeline*>(&pipeline);
    if (!native || !rendering_) { error_ = "invalid Vulkan pipeline or render pass"; return; }
    pipeline_ = native; constants_.assign(native->reflection.pushConstantSize, 0);
    vkCmdBindPipeline(device_.state_->slots[device_.state_->slot].command, VK_PIPELINE_BIND_POINT_GRAPHICS, native->pipeline);
}
void FVulkanCommandList::SetCullMode(ERHICullMode mode) {
    if (!rendering_) { error_ = "Vulkan render pass is not active"; return; }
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
void FVulkanCommandList::SetTexture(unsigned, const FRHITexture&) { error_ = "Vulkan textures unavailable until V3"; }
void FVulkanCommandList::SetUniformBytes(int location, const void* bytes, size_t size) {
    if (location < 0) return;
    if (static_cast<size_t>(location) + size > constants_.size()) { error_ = "Vulkan push constant out of range"; return; }
    std::memcpy(constants_.data() + location, bytes, size);
}
void FVulkanCommandList::SetUniform(int l, int v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, unsigned v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, float v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, const glm::vec2& v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, const glm::vec3& v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, const glm::vec4& v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniform(int l, const glm::mat3& v) {
    float packed[12] = {}; for (size_t c = 0; c < 3; ++c) for (size_t r = 0; r < 3; ++r) packed[c * 4 + r] = v[c][r];
    SetUniformBytes(l, packed, sizeof(packed));
}
void FVulkanCommandList::SetUniform(int l, const glm::mat4& v) { SetUniformBytes(l, &v, sizeof(v)); }
void FVulkanCommandList::SetUniformArray(int l, const glm::vec3* v, std::uint32_t n) {
    if (!v || !n || l < 0) return;
    std::vector<float> packed(static_cast<size_t>(n) * 4, 0.0f);
    for (uint32_t i = 0; i < n; ++i) for (size_t j = 0; j < 3; ++j) packed[i * 4 + j] = v[i][j];
    SetUniformBytes(l, packed.data(), packed.size() * sizeof(float));
}
void FVulkanCommandList::Push() {
    auto* native = static_cast<FVulkanGraphicsPipeline*>(pipeline_);
    if (!native || !rendering_) { error_ = "missing Vulkan pipeline or render pass"; return; }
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
bool FVulkanCommandList::CheckError(const char*, std::string& error) { error = error_; return error_.empty(); }
