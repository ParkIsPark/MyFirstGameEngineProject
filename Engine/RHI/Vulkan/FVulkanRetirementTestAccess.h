#pragma once
#include "VulkanInclude.h"
class FVulkanDevice;
class FRHIBuffer;
// Render-thread-only diagnostic access; does not advance the completed serial.
struct FVulkanRetirementTestAccess {
    static VkBuffer Handle(const FVulkanDevice& device, const FRHIBuffer& buffer);
    static bool Pending(const FVulkanDevice& device, VkBuffer buffer);
    static void Collect(FVulkanDevice& device);
};
