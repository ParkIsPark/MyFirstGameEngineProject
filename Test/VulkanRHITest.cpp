#include "FVulkanDevice.h"
#include "FRHIDevice.h"
#include "RHIResources.h"
#include "VulkanInclude.h"
#include "FVulkanShader.h"
#include "UHardwareRasterizer.h"
#include "UHardwareGBuffer.h"
#include "FMeshDrawCommand.h"
#include "FGlobalShaderMap.h"
#include "UGPUMeshCache.h"
#include "../ThirdParty/SPIRV-Reflect/spirv_reflect.h"
#define GLFW_DLL
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <cassert>
#include <array>
#include <cstring>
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
        FVulkanShaderModuleSet missingShader; std::string missingDiagnostic;
        assert(!LoadVulkanShader("WrongStage", 0, missingShader, missingDiagnostic));
        assert(missingDiagnostic.find("SPIR-V missing:") != std::string::npos &&
               missingDiagnostic.find("WrongStage.p0.frag.spv") != std::string::npos);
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
    UHardwareRasterizer rasterizer;
    if (!rasterizer.Init(device, device.ContextGeneration(), &error)) { std::cerr << "Vulkan raster init: " << error << '\n'; return 1; }
    const std::uint8_t pixels[] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    FRHITextureDesc textureDesc; textureDesc.width = 2; textureDesc.height = 2;
    textureDesc.initialData = pixels; textureDesc.format = ERHIPixelFormat::RGBA8;
    auto uploaded = device.CreateTexture(textureDesc); assert(uploaded);
    std::vector<std::uint8_t> readback; assert(device.DebugReadbackTexture(*uploaded, readback, error));
    assert(readback.size() == sizeof(pixels) && std::equal(readback.begin(), readback.end(), pixels));
    const float clear[4] = {0, 0, 0, 1};
    const float vertices[] = {0, 1, 2, 3};
    const auto initial = device.RetiredBufferReleaseCount();
    assert(device.BeginFrame());
    const auto imageReleases = device.RetiredTextureReleaseCount();
    uploaded.reset();
    assert(device.RetiredTextureReleaseCount() == imageReleases);
    auto buffer = device.CreateBuffer(ERHIBufferUsage::Vertex, vertices, sizeof(vertices));
    assert(buffer); buffer.reset();
    device.ClearAndPresent(clear);
    assert(device.BeginFrame()); device.ClearAndPresent(clear);
    assert(device.BeginFrame());
    assert(device.RetiredBufferReleaseCount() == initial + 1);
    assert(device.RetiredTextureReleaseCount() == imageReleases + 1);
    device.ClearAndPresent(clear);
    assert(device.BeginFrame());
    assert(device.RetiredBufferReleaseCount() == initial + 1);
    device.ClearAndPresent(clear);
    {
        std::array<std::unique_ptr<FRHITexture>, 8> colors;
        FRHIRenderPassDesc pass; pass.width = pass.height = 32;
        for (unsigned i = 0; i < colors.size(); ++i) {
            colors[i] = device.CreateTexture(UHardwareGBuffer::PooledColorDesc(i, 32, 32)); assert(colors[i]);
            FRHIColorAttachment attachment; attachment.texture = colors[i].get(); attachment.load = ERHILoadOp::Clear;
            pass.colors.push_back(attachment);
        }
        auto depth = device.CreateTexture(UHardwareGBuffer::PooledDepthDesc(32, 32)); assert(depth);
        pass.depth.texture = depth.get(); pass.depth.load = ERHILoadOp::Clear;
        assert(device.BeginFrame());
        const Vertex triangle[] = {{{-0.8f,-0.8f,0.5f},{0,0,1},{0,0}}, {{0.8f,-0.8f,0.5f},{0,0,1},{1,0}}, {{0,0.8f,0.5f},{0,0,1},{0.5f,1}}};
        const uint32_t indices[] = {0,1,2};
        FMeshInstanceData instance{}; instance.model = glm::mat4(1); instance.normal = glm::mat3(1);
        instance.identities = {37, 5}; instance.albedoShininess = {1,1,1,1};
        auto verticesBuffer = device.CreateBuffer(ERHIBufferUsage::Vertex, triangle, sizeof(triangle));
        auto indicesBuffer = device.CreateBuffer(ERHIBufferUsage::Index, indices, sizeof(indices));
        auto instanceBuffer = device.CreateBuffer(ERHIBufferUsage::Instance, &instance, sizeof(instance));
        assert(verticesBuffer && indicesBuffer && instanceBuffer);
        auto desc = FBaseShader::Description(); desc.depthCompare = ERHIDepthCompare::Always; desc.depthWrite = true; desc.cullMode = ERHICullMode::None;
        auto* pipeline = device.GetOrCreatePipeline(desc, error); if (!pipeline) { std::cerr << error << '\n'; return 1; }
        FShaderParameterLayout layout; assert(device.BuildShaderParameterLayout(*pipeline, FBaseShader::Fields(), layout, error));
        auto commands = device.CreateCommandList(); assert(commands);
        commands->BeginRenderPass(pass); commands->SetPipeline(*pipeline);
        commands->SetVertexInput(*verticesBuffer, desc.vertexLayout, indicesBuffer.get());
        commands->SetInstanceInput(*instanceBuffer, desc.instanceLayout, 0);
        FBaseShader::FParameters params{}; params.uViewProjection = glm::mat4(1); params.uShadingModel = 2;
        commands->SetParameters(*pipeline, &params, layout); commands->DrawIndexedInstanced(3, 0, 1);
        FMeshInstanceData updated[] = {instance, instance}; updated[0].identities.x = 38;
        assert(device.UpdateBuffer(*instanceBuffer, updated, sizeof(updated)));
        commands->SetPipeline(*pipeline); commands->SetInstanceInput(*instanceBuffer, desc.instanceLayout, 0);
        commands->SetParameters(*pipeline, &params, layout); commands->DrawIndexedInstanced(3, 0, 1);
        commands->EndRenderPass();
        if (!commands->CheckError("raster", error)) { std::cerr << error << '\n'; return 1; }
        commands.reset(); device.PresentRendered(); device.WaitIdle();
        std::vector<uint8_t> identity; assert(device.DebugReadbackTexture(*colors[5], identity, error));
        bool found = false;
        for (size_t i = 0; i + 8 <= identity.size(); i += 8) { uint32_t id; std::memcpy(&id, identity.data() + i, sizeof(id)); if (id == 38) found = true; }
        assert(found);
    }
    {
        FRHIMeshUploadAdapter adapter; UGPUMeshCache cache(adapter); cache.SetDevice(&device);
        auto mesh = std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(0.5f))); assert(mesh);
        auto oldTarget = device.CreateTexture(UHardwareGBuffer::PooledColorDesc(0, 32, 32)); assert(oldTarget);
        const auto previousReleases = device.RetiredTextureReleaseCount();
        assert(device.BeginFrame());
        cache.Acquire(*mesh, device.ContextGeneration());
        mesh->vertices[0].position.x += 0.1f; mesh->MarkGeometryDirty();
        cache.Acquire(*mesh, device.ContextGeneration());
        assert(cache.Stats().uploads == 1 && cache.Stats().reuploads == 1);
        oldTarget.reset();
        auto resized = device.CreateTexture(UHardwareGBuffer::PooledColorDesc(0, 64, 48)); assert(resized);
        assert(device.RetiredTextureReleaseCount() == previousReleases);
        device.ClearAndPresent(clear);
        assert(device.BeginFrame()); device.ClearAndPresent(clear);
        assert(device.BeginFrame()); assert(device.RetiredTextureReleaseCount() > previousReleases); device.ClearAndPresent(clear);
        cache.Clear(); cache.SetDevice(nullptr);
    }
    rasterizer.Shutdown();
    device.Shutdown();
    assert(device.ValidationMessageCount() == 0);
    glfwDestroyWindow(window); glfwTerminate(); volkFinalize();
    std::cout << "Vulkan RHI interface and active-frame upload retirement: PASS\n";
}
