#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct FVulkanBindingInfo { std::string name; uint32_t set = 0, binding = 0, descriptorType = 0, count = 1; };
struct FVulkanPushConstantMember { std::string name; uint32_t offset = 0, size = 0; };
struct FVulkanShaderReflection {
    std::vector<FVulkanBindingInfo> bindings;
    std::vector<FVulkanPushConstantMember> pushConstants;
    uint32_t pushConstantSize = 0;
};
struct FVulkanShaderModuleSet {
    std::vector<uint32_t> vertexWords, fragmentWords;
    FVulkanShaderReflection reflection;
};
bool LoadVulkanShader(const std::string& name, uint32_t permutation, FVulkanShaderModuleSet& out, std::string& err);
