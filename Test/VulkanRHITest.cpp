#include "FVulkanDevice.h"
#include "FRHIDevice.h"
#include "RHIResources.h"
#include "VulkanInclude.h"
#include "FVulkanShader.h"
#include "../ThirdParty/SPIRV-Reflect/spirv_reflect.h"
#define GLFW_DLL
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <type_traits>
#include <iostream>

static_assert(std::is_base_of<FRHIDevice, FVulkanDevice>::value, "Vulkan device implements FRHIDevice");
int main() {
    FRHIGraphicsPipelineDesc desc;
    desc.shaderName = "TestCube";
    wchar_t executable[32768] = {};
    assert(GetModuleFileNameW(nullptr, executable, 32768) > 0);
    const auto shaders = std::filesystem::path(executable).parent_path() / "Shaders";
    const auto vertexPath = shaders / "ReflectionProbe.p0.vert.spv";
    const auto fragmentPath = shaders / "ReflectionProbe.p0.frag.spv";
    if (std::filesystem::exists(vertexPath) && std::filesystem::exists(fragmentPath)) {
        std::filesystem::copy_file(vertexPath, shaders / "WrongStage.p0.vert.spv", std::filesystem::copy_options::overwrite_existing);
        std::ifstream source(fragmentPath, std::ios::binary | std::ios::ate); assert(source);
        const auto bytes = source.tellg(); assert(bytes > 0 && bytes % 4 == 0);
        std::vector<uint32_t> words(static_cast<size_t>(bytes) / 4); source.seekg(0);
        assert(source.read(reinterpret_cast<char*>(words.data()), bytes));
        SpvReflectShaderModule module{};
        assert(spvReflectCreateShaderModule(words.size() * 4, words.data(), &module) == SPV_REFLECT_RESULT_SUCCESS);
        assert(module.descriptor_binding_count > 0);
        assert(spvReflectChangeDescriptorBindingNumbers(&module, &module.descriptor_bindings[0],
            SPV_REFLECT_BINDING_NUMBER_DONT_CHANGE, 0) == SPV_REFLECT_RESULT_SUCCESS);
        std::ofstream wrong(shaders / "WrongStage.p0.frag.spv", std::ios::binary | std::ios::trunc);
        wrong.write(reinterpret_cast<const char*>(spvReflectGetCode(&module)), spvReflectGetCodeSize(&module)); wrong.close();
        spvReflectDestroyShaderModule(&module);
        FVulkanShaderModuleSet shader; std::string diagnostic;
        assert(!LoadVulkanShader("WrongStage", 0, shader, diagnostic));
        assert(diagnostic.find("does not match shader stage") != std::string::npos);
        std::cout << "Invalid descriptor stage set rejected: PASS\n";
    }
    std::cout << "Vulkan RHI CPU/interface checks: PASS\n";
    if (!glfwInit()) { std::cout << "SKIP: GLFW initialization unavailable\n"; return 0; }
    if (!glfwVulkanSupported()) {
        glfwTerminate(); std::cout << "SKIP: Vulkan loader or driver unavailable\n"; return 0;
    }
    if (volkInitialize() != VK_SUCCESS) {
        glfwTerminate(); std::cout << "SKIP: Vulkan loader initialization failed\n"; return 0;
    }
    glfwDefaultWindowHints(); glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API); glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* window = glfwCreateWindow(64, 64, "Vulkan serial test", nullptr, nullptr);
    if (!window) {
        glfwTerminate(); volkFinalize(); std::cout << "SKIP: Vulkan window unavailable\n"; return 0;
    }
    FVulkanDevice device; std::string error;
    if (!device.Initialize(window, true, error)) {
        device.Shutdown(); glfwDestroyWindow(window); glfwTerminate(); volkFinalize();
        const bool unavailable = error == "GLFW supplied no Vulkan extensions" || error == "vkCreateInstance failed" ||
            error == "window surface creation failed" || error == "no Vulkan 1.3 graphics/present device matching requirements";
        if (unavailable) { std::cout << "SKIP: " << error << '\n'; return 0; }
        std::cerr << "Vulkan initialization failure: " << error << '\n'; return 1;
    }
    device.RequestResize(64, 64);
    const float clear[4] = {0, 0, 0, 1};
    const float vertices[] = {0, 1, 2, 3};
    const auto initial = device.RetiredBufferReleaseCount();
    assert(device.BeginFrame());
    auto buffer = device.CreateBuffer(ERHIBufferUsage::Vertex, vertices, sizeof(vertices));
    assert(buffer); buffer.reset();
    device.ClearAndPresent(clear);
    assert(device.BeginFrame()); device.ClearAndPresent(clear);
    assert(device.BeginFrame());
    assert(device.RetiredBufferReleaseCount() == initial);
    device.ClearAndPresent(clear);
    assert(device.BeginFrame());
    assert(device.RetiredBufferReleaseCount() == initial + 1);
    device.ClearAndPresent(clear);
    device.Shutdown();
    assert(device.ValidationMessageCount() == 0);
    glfwDestroyWindow(window); glfwTerminate(); volkFinalize();
    std::cout << "Vulkan RHI interface and active-frame upload retirement: PASS\n";
}
