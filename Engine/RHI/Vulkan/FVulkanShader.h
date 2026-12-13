#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct FVulkanBindingInfo { std::string name; uint32_t set = 0, binding = 0, descriptorType = 0, count = 1, blockSize = 0; bool cube = false, array = false; };
struct FVulkanBlockMember {
    std::string name;
    uint32_t set = 0, binding = 0, offset = 0, size = 0, arrayStride = 0;
    uint32_t arrayCount = 0, matrixStride = 0;
    int parameterType = -1;
};
using FVulkanPushConstantMember = FVulkanBlockMember;
struct FVulkanShaderReflection {
    std::vector<FVulkanBindingInfo> bindings;
    std::vector<FVulkanBlockMember> blockMembers;
    std::vector<FVulkanPushConstantMember> pushConstants;
    uint32_t pushConstantSize = 0;
};
struct FVulkanShaderModuleSet {
    std::vector<uint32_t> vertexWords, geometryWords, fragmentWords, computeWords, tessControlWords, tessEvaluationWords;
    FVulkanShaderReflection reflection;
};
bool LoadVulkanShader(const std::string& name, uint32_t permutation, FVulkanShaderModuleSet& out, std::string& err);
bool LoadVulkanComputeShader(const std::string& name, uint32_t permutation, FVulkanShaderModuleSet& out, std::string& err);
