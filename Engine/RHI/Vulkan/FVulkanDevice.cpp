#include "FVulkanDevice.h"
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
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

struct FVulkanDevice::FState {
    GLFWwindow* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkSemaphore> renderDone;
    struct FSlot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer command = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
        VkBuffer readback = VK_NULL_HANDLE;
        VkDeviceMemory readbackMemory = VK_NULL_HANDLE;
    } slots[2];
    uint32_t slot = 0, image = 0;
    bool resize = true, begun = false;
    bool canCapture = false, hasPresented = false;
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
}

FVulkanDevice::FVulkanDevice() : state_(std::make_unique<FState>()) {}
FVulkanDevice::~FVulkanDevice() { Shutdown(); }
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
        for (auto sem : s.renderDone) vkDestroySemaphore(s.device, sem, nullptr);
        for (auto view : s.views) vkDestroyImageView(s.device, view, nullptr);
        if (s.swapchain) vkDestroySwapchainKHR(s.device, s.swapchain, nullptr);
        for (auto& slot : s.slots) {
            if (slot.readback) vkDestroyBuffer(s.device, slot.readback, nullptr);
            if (slot.readbackMemory) vkFreeMemory(s.device, slot.readbackMemory, nullptr);
            if (slot.acquired) vkDestroySemaphore(s.device, slot.acquired, nullptr);
            if (slot.fence) vkDestroyFence(s.device, slot.fence, nullptr);
            if (slot.pool) vkDestroyCommandPool(s.device, slot.pool, nullptr);
        }
        vkDestroyDevice(s.device, nullptr); s.device = VK_NULL_HANDLE;
    }
    if (s.surface) vkDestroySurfaceKHR(s.instance, s.surface, nullptr);
    if (s.messenger) vkDestroyDebugUtilsMessengerEXT(s.instance, s.messenger, nullptr);
    if (s.instance) vkDestroyInstance(s.instance, nullptr);
    s.surface = VK_NULL_HANDLE; s.messenger = VK_NULL_HANDLE; s.instance = VK_NULL_HANDLE;
}
void FVulkanDevice::RequestResize(int width, int height) {
    state_->requestedWidth = width; state_->requestedHeight = height; state_->resize = true;
}
uint32_t FVulkanDevice::ValidationMessageCount() const { return state_->validationMessages.load(); }
uint32_t FVulkanDevice::MinimizedFrameCount() const { return state_->minimizedFrames.load(); }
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
        ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.preTransform = caps.currentTransform;
        ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR; ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        ci.clipped = s.captureRequested ? VK_FALSE : VK_TRUE;
        const VkSwapchainKHR oldSwapchain = s.swapchain;
        ci.oldSwapchain = oldSwapchain;
        VkSwapchainKHR newSwapchain = VK_NULL_HANDLE;
        const VkResult created = vkCreateSwapchainKHR(s.device, &ci, nullptr, &newSwapchain);
        for (auto sem : s.renderDone) vkDestroySemaphore(s.device, sem, nullptr);
        for (auto view : s.views) vkDestroyImageView(s.device, view, nullptr);
        s.renderDone.clear(); s.views.clear(); s.images.clear();
        if (oldSwapchain) vkDestroySwapchainKHR(s.device, oldSwapchain, nullptr);
        s.swapchain = VK_NULL_HANDLE; s.hasPresented = false;
        if (created != VK_SUCCESS) return false;
        s.swapchain = newSwapchain; s.format = chosen.format; s.extent = extent;
        s.canCapture = s.captureRequested && (ci.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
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
    VkResult acquired = vkAcquireNextImageKHR(s.device, s.swapchain, UINT64_MAX, slot.acquired, VK_NULL_HANDLE, &s.image);
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) { s.resize = true; return false; }
    if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) return false;
    if (acquired == VK_SUBOPTIMAL_KHR) s.resize = true;
    if (vkResetFences(s.device, 1, &slot.fence) != VK_SUCCESS || vkResetCommandPool(s.device, slot.pool, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(slot.command, &begin) != VK_SUCCESS) return false;
    s.begun = true;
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
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT; barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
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
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.waitSemaphoreCount = 1; submit.pWaitSemaphores = &slot.acquired;
    submit.pWaitDstStageMask = &waitStage; submit.commandBufferCount = 1; submit.pCommandBuffers = &slot.command;
    submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &s.renderDone[s.image];
    if (vkQueueSubmit(s.queue, 1, &submit, slot.fence) == VK_SUCCESS) {
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR}; present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &s.renderDone[s.image]; present.swapchainCount = 1; present.pSwapchains = &s.swapchain; present.pImageIndices = &s.image;
        VkResult result = vkQueuePresentKHR(s.queue, &present);
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) { s.lastSlot = s.slot; s.hasPresented = true; }
        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) s.resize = true;
    }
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
