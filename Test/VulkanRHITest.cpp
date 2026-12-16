#include "FVulkanDevice.h"
#include "FVulkanRetirementTestAccess.h"
#include "FRHIDevice.h"
#include "RHIResources.h"
#include "VulkanInclude.h"
#include "FVulkanShader.h"
#include "UHardwareRasterizer.h"
#include "UHardwareGBuffer.h"
#include "FMeshDrawCommand.h"
#include "FGlobalShaderMap.h"
#include "UGPUMeshCache.h"
#include "FImGuiVulkanRenderer.h"
#include "FOpenGLDevice.h"
#include "FRenderTarget.h"
#include "FConsoleManager.h"
#include "FEnvironmentIBL.h"
#include "FRenderScene.h"
#include "FSceneRenderer.h"
#include "FScene.h"
#include "UWorld.h"
#include "UScene.h"
#include "AActor.h"
#include "ACamera.h"
#include "UMesh.h"
#include "UMeshComponent.h"
#include "FMeshRenderData.h"
#include "ULandscapeComponent.h"
#include "URay.h"
#include "EditorEngine.h"
#include "RenderingThread.h"
#include "../Engine/Mesh/MaterialShading.h"
#include "imgui.h"
#include <GL/glew.h>
#include <glm/gtc/packing.hpp>
#include "../ThirdParty/SPIRV-Reflect/spirv_reflect.h"
#define GLFW_DLL
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <cassert>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <type_traits>
#include <iostream>
#include <chrono>
#include <crtdbg.h>
#include <thread>



static_assert(std::is_base_of<FRHIDevice, FVulkanDevice>::value, "Vulkan device implements FRHIDevice");
static bool ReadAsync(FRHIDevice& device, FRHITexture& texture, std::vector<std::uint8_t>& bytes, std::string& error) {
    bool called=false,ok=false;
    device.ReadbackTexture(texture,[&](FRHIReadbackResult&& result) {called=true; ok=result.ok; bytes=std::move(result.bytes); error=std::move(result.error);});
    device.FlushReadbacks(); return called && ok;
}

static glm::dvec2 IntegrateEnvironmentBRDF(double noV, double roughness)
{
    // Midpoint integration over light directions, in uniform solid angle.
    // This does not use the shader's half-vector importance sampling or PDF.
    constexpr int rows = 384, columns = 768;
    constexpr double pi = 3.141592653589793;
    const double r2 = roughness * roughness;
    const glm::dvec3 view(std::sqrt(1.0 - noV * noV), 0.0, noV);
    glm::dvec2 integral(0.0);
    for (int x = 0; x < columns; ++x) {
        const double phi = 2.0 * pi * (x + 0.5) / columns;
        const double dx = std::cos(phi), dy = std::sin(phi);
        for (int y = 0; y < rows; ++y) {
            const double noL = (y + 0.5) / rows;
            const double sine = std::sqrt(1.0 - noL * noL);
            const auto half = glm::normalize(view + glm::dvec3(dx * sine, dy * sine, noL));
            const double voH = glm::dot(view, half);
            const double den = 1.0 + (r2 - 1.0) * half.z * half.z;
            const double D = r2 / (pi * den * den);
            const double G = (std::min)(1.0, 2.0 * half.z * (std::min)(noV, noL) / voH);
            const double grazing = std::pow(1.0 - voH, 5.0);
            integral += glm::dvec2(1.0 - grazing, grazing) * (D * G);
        }
    }
    return integral * (2.0 * pi / (4.0 * noV * rows * columns));
}

static glm::vec3 ReadHalfRGB(const std::vector<std::uint8_t>& bytes, size_t pixel)
{
    std::uint16_t half[4];
    std::memcpy(half, &bytes.at(pixel * sizeof(half)), sizeof(half));
    return {glm::unpackHalf1x16(half[0]), glm::unpackHalf1x16(half[1]), glm::unpackHalf1x16(half[2])};
}

static glm::vec3 CubeTexelDirection(unsigned face, unsigned x, unsigned y, unsigned size)
{
    const float u = 2.f * (x + .5f) / size - 1.f;
    const float v = 2.f * (y + .5f) / size - 1.f;
    const glm::vec3 directions[] = {{1,-v,-u}, {-1,-v,u}, {u,1,v}, {u,-1,-v}, {u,-v,1}, {-u,-v,-1}};
    return glm::normalize(directions[face]);
}

static bool CheckEnvironmentIBL(FVulkanDevice& device, std::string& error)
{
    auto* map = device.GlobalShaderMap();
    if (!map || !map->Init(device, error)) return false;
    const auto native = device.NativeInfo();
    uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(native.physicalDevice, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(native.physicalDevice, &familyCount, families.data());
    const auto timestampBits = families.at(native.queueFamily).timestampValidBits;
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(native.physicalDevice, &properties);
    struct TimestampPool {
        VkDevice device;
        VkQueryPool handle = VK_NULL_HANDLE;
        ~TimestampPool() { if (handle) vkDestroyQueryPool(device, handle, nullptr); }
    } timestamps{native.device};
    if (timestampBits) {
        VkQueryPoolCreateInfo desc{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        desc.queryType = VK_QUERY_TYPE_TIMESTAMP;
        desc.queryCount = 3;
        assert(vkCreateQueryPool(native.device, &desc, nullptr, &timestamps.handle) == VK_SUCCESS);
    }

    constexpr int width = 1024, height = 512;
    constexpr float pi = 3.141592653589793f;
    const glm::vec3 base(.8f, .6f, 1.25f), slope(.35f, .4f, .65f);
    const auto makePanorama = [&](const auto& environmentColor, std::vector<glm::vec3>& pixels) {
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
            const float phi = pi * (2.f * (x + .5f) / width - 1.f);
            const float latitude = pi * ((y + .5f) / height - .5f);
            pixels[y * width + x] = environmentColor(glm::vec3(std::cos(phi) * std::cos(latitude),
                std::sin(latitude), std::sin(phi) * std::cos(latitude)));
        }
    };
    std::vector<glm::vec3> pixels(width * height);
    makePanorama([&](const glm::vec3& direction) { return base + direction * slope; }, pixels);
    FRHITextureDesc hdrDesc;
    hdrDesc.width = width;
    hdrDesc.height = height;
    hdrDesc.format = ERHIPixelFormat::RGB16F;
    hdrDesc.addressU = ERHITextureAddress::Repeat;
    hdrDesc.minFilter = hdrDesc.magFilter = ERHITextureFilter::Linear;
    hdrDesc.generateMipmaps = true;
    hdrDesc.initialData = pixels.data();
    std::unique_ptr<FRHITexture> hdr, sunHDRI;
    FRenderEnvironment environment;
    FEnvironmentIBL ibl;
    const auto bake = [&](const char* label, FRHITexture* source,
                          std::unique_ptr<FRHITexture>* upload = nullptr) {
        assert(device.BeginFrame());
        const auto buffer = device.CurrentFrameCommandBuffer();
        if (label && timestamps.handle) {
            vkCmdResetQueryPool(buffer, timestamps.handle, 0, 3);
            vkCmdWriteTimestamp2(buffer, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, timestamps.handle, 0);
        }
        if (upload) {
            *upload = device.CreateTexture(hdrDesc);
            assert(*upload);
            source = upload->get();
        }
        ibl.SetSource(source, environment);
        if (label && timestamps.handle)
            vkCmdWriteTimestamp2(buffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, timestamps.handle, 1);
        auto commands = device.CreateCommandList();
        const bool ok = commands && ibl.Prepare(device, *commands, source, error);
        commands.reset();
        if (label && timestamps.handle)
            vkCmdWriteTimestamp2(buffer, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, timestamps.handle, 2);
        device.PresentRendered();
        device.WaitIdle();
        if (label && timestamps.handle) {
            alignas(8) std::uint64_t ticks[3]{}; // VK_QUERY_RESULT_64_BIT also requires this on Win32.
            assert(vkGetQueryPoolResults(native.device, timestamps.handle, 0, 3, sizeof(ticks), ticks,
                                         sizeof(ticks[0]), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS);
            const auto mask = timestampBits == 64 ? UINT64_MAX : (std::uint64_t{1} << timestampBits) - 1;
            const double tickMs = properties.limits.timestampPeriod * 1e-6;
            std::cout << "IBL " << label << " GPU upload and mip generation: "
                      << double((ticks[1] - ticks[0]) & mask) * tickMs << " ms, bake: "
                      << double((ticks[2] - ticks[1]) & mask) * tickMs << " ms\n";
        }
        return ok;
    };
    if (!bake("HDRI with LUT", nullptr, &hdr)) return false;
    assert(ibl.Allocations() == 3 && ibl.Releases() == 0);

    auto maps = ibl.Textures();
    const auto lutId = maps.brdfLUT->ResourceId();
    auto prefilterId = maps.prefiltered->ResourceId();
    auto irradianceId = maps.irradiance->ResourceId();
    std::vector<std::uint8_t> bytes;
    if (!ReadAsync(device, *maps.brdfLUT, bytes, error)) return false;
    const unsigned lutSize = maps.brdfLUT->Desc().width;
    for (const auto point : {glm::vec2(.23f, .32f), glm::vec2(.56f, .58f), glm::vec2(.86f, .91f)}) {
        const unsigned x = unsigned(point.x * lutSize), y = unsigned(point.y * lutSize);
        const double noV = (x + .5) / lutSize, roughness = (y + .5) / lutSize;
        const auto cpu = IntegrateEnvironmentBRDF(noV, roughness);
        const glm::dvec2 gpu(ReadHalfRGB(bytes, y * lutSize + x));
        std::cout << "BRDF NoV=" << noV << " r=" << roughness << " GPU=(" << gpu.x << ',' << gpu.y
                  << ") CPU=(" << cpu.x << ',' << cpu.y << ")\n";
        if (!(glm::length(cpu - gpu) <= .005)) { error = "BRDF LUT exceeds integration tolerance"; return false; }
    }

    if (!ReadAsync(device, *maps.prefiltered, bytes, error)) return false;
    const unsigned size = maps.prefiltered->Desc().width;
    float maxError = 0.f;
    for (unsigned y : {0u, size / 2, size - 1}) for (unsigned x : {0u, size / 2, size - 1}) {
        for (unsigned face = 0; face < 6; ++face) {
            const auto actual = ReadHalfRGB(bytes, (face * size + y) * size + x);
            const auto delta = glm::length(actual - (base + slope * CubeTexelDirection(face, x, y, size)));
            if (!(delta <= .004f)) { error = "prefilter mip 0 differs from the source direction"; return false; }
            maxError = (std::max)(maxError, delta);
        }
    }
    std::cout << "IBL prefilter mip 0: PASS (54 directions, max RGB error " << maxError << ")\n";

    // For an affine directional source, the normalized cosine integral is
    // a + (2/3)bN. Sample every face, including directions far from the axes.
    if (!ReadAsync(device, *maps.irradiance, bytes, error)) return false;
    const unsigned irradianceSize = maps.irradiance->Desc().width;
    maxError = 0.f;
    for (unsigned face = 0; face < 6; ++face) for (unsigned y = 0; y < irradianceSize; ++y)
        for (unsigned x = 0; x < irradianceSize; ++x) {
            const auto expected = base + (2.f / 3.f) * slope * CubeTexelDirection(face, x, y, irradianceSize);
            const auto delta = glm::length(ReadHalfRGB(bytes, (face * irradianceSize + y) * irradianceSize + x) - expected);
            maxError = (std::max)(maxError, delta);
            if (!(delta <= .012f)) { error = "directional irradiance exceeds the analytic error bound"; return false; }
        }
    std::cout << "IBL directional irradiance: PASS (max RGB error " << maxError << ")\n";

    // Project each mip onto the source's directional lobe. GGX blur reduces
    // its amplitude monotonically. At r=1 the cosine-weighted result is 2/3.
    double lastContrast = 1.001;
    std::cout << "IBL GGX mip contrast:";
    for (unsigned mip = 1; size >> mip; ++mip) {
        bool read = false;
        device.ReadbackTextureMip(*maps.prefiltered, mip, [&](FRHIReadbackResult&& result) {
            read = result.ok; bytes = std::move(result.bytes); error = std::move(result.error);
        });
        device.FlushReadbacks();
        if (!read) return false;
        const unsigned extent = size >> mip;
        double projection = 0., norm = 0.;
        for (unsigned face = 0; face < 6; ++face) for (unsigned y = 0; y < extent; ++y)
            for (unsigned x = 0; x < extent; ++x) {
                const auto lobe = slope * CubeTexelDirection(face, x, y, extent);
                const auto color = ReadHalfRGB(bytes, (face * extent + y) * extent + x);
                projection += glm::dot(color - base, lobe);
                norm += glm::dot(lobe, lobe);
            }
        const double contrast = projection / norm;
        std::cout << ' ' << contrast;
        if (!(contrast > .64 && contrast < lastContrast)) {
            error = "prefiltered mips do not progressively blur the source"; return false;
        }
        lastContrast = contrast;
    }
    std::cout << '\n';
    if (std::abs(lastContrast - 2. / 3.) > .02) { error = "r=1 prefilter disagrees with cosine convolution"; return false; }

    // With HDRI bound, changes to the hidden gradient and draw-time tint keep the same bake.
    environment.horizon = environment.zenith = glm::vec3(.25f, .5f, 1.5f);
    environment.tint = glm::vec3(.5f);
    if (!bake(nullptr, hdr.get())) return false;
    assert(ibl.Textures().prefiltered->ResourceId() == prefilterId);
    assert(ibl.Textures().irradiance->ResourceId() == irradianceId);
    assert(ibl.Allocations() == 3 && ibl.Releases() == 0);
    if (!bake(nullptr, nullptr)) return false;
    maps = ibl.Textures();
    assert(maps.prefiltered->ResourceId() != prefilterId && maps.irradiance->ResourceId() != irradianceId);
    assert(maps.brdfLUT->ResourceId() == lutId);
    if (!ReadAsync(device, *maps.irradiance, bytes, error)) return false;
    for (size_t pixel = 0; pixel < bytes.size() / 8; ++pixel) {
        if (!(glm::length(ReadHalfRGB(bytes, pixel) - environment.horizon) <= .001f)) {
            error = "constant irradiance does not conserve the source radiance"; return false;
        }
    }
    prefilterId = maps.prefiltered->ResourceId();
    environment.zenith *= 2.f;
    if (!bake(nullptr, nullptr)) return false;
    assert(ibl.Textures().prefiltered->ResourceId() != prefilterId);
    prefilterId = ibl.Textures().prefiltered->ResourceId();
    const auto sameSky = environment;
    assert(!ibl.SetSource(nullptr, sameSky)); // A fresh world can use the same sky values.
    assert(ibl.Textures().prefiltered->ResourceId() == prefilterId);

    const auto sunDirection = glm::normalize(glm::vec3(.45f, .70f, .55f));
    makePanorama([&](const glm::vec3& direction) {
        const float intensity = glm::dot(direction, sunDirection) > std::cos(.018f) ? 10000.f : 0.f;
        return glm::vec3(.025f + intensity);
    }, pixels);
    if (!bake("HDRI sun disc with cached LUT", nullptr, &sunHDRI)) return false;
    maps = ibl.Textures();
    if (!ReadAsync(device, *maps.irradiance, bytes, error)) return false;
    float peak = 0.f, maxNeighbourDelta = 0.f;
    double squaredDelta = 0.;
    std::size_t pairs = 0;
    const auto accumulate = [&](float a, float b) {
        const float delta = std::abs(a - b);
        maxNeighbourDelta = (std::max)(maxNeighbourDelta, delta);
        squaredDelta += delta * delta;
        ++pairs;
    };
    for (unsigned face = 0; face < 6; ++face) for (unsigned y = 0; y < irradianceSize; ++y)
        for (unsigned x = 0; x < irradianceSize; ++x) {
            const auto index = (face * irradianceSize + y) * irradianceSize + x;
            const float current = ReadHalfRGB(bytes, index).r;
            peak = (std::max)(peak, current);
            if (x + 1 < irradianceSize) accumulate(current, ReadHalfRGB(bytes, index + 1).r);
            if (y + 1 < irradianceSize) accumulate(current, ReadHalfRGB(bytes, index + irradianceSize).r);
        }
    const auto rms = std::sqrt(squaredDelta / pairs);
    std::cout << "IBL HDRI sun irradiance: peak " << peak << ", neighbour RMS " << rms
              << ", max neighbour delta " << maxNeighbourDelta << '\n';
    if (!(peak > 2.f && peak < 5.f && rms < .08 * peak && maxNeighbourDelta < .22f * peak)) {
        error = "bright sun irradiance falls outside the energy or spatial smoothness bound"; return false;
    }
    assert(ibl.Textures().brdfLUT->ResourceId() == lutId);
    ibl.Reset();
    assert(ibl.Allocations() == ibl.Releases());
    std::cout << "IBL constant energy, source reuse, LUT reuse and lifetime counters: PASS\n";
    return true;
}

static bool CheckMaterialShading(FVulkanDevice& device, std::string& error)
{
    FRHIGraphicsPipelineDesc desc;
    desc.shaderName = "MaterialShadingProbe";
    desc.vertexSource = desc.fragmentSource = "";
    desc.colorFormats = {ERHIPixelFormat::RGBA32F};
    auto* pipeline = device.GetOrCreatePipeline(desc, error);
    FRHITextureDesc targetDesc;
    targetDesc.width = 24;
    targetDesc.height = 16;
    targetDesc.format = ERHIPixelFormat::RGBA32F;
    targetDesc.renderTarget = true;
    auto target = device.CreateTexture(targetDesc);
    if (!pipeline || !target || !device.BeginFrame()) return false;

    auto commands = device.CreateCommandList();
    FRHIRenderPassDesc pass;
    pass.width = targetDesc.width;
    pass.height = targetDesc.height;
    FRHIColorAttachment color;
    color.texture = target.get();
    color.load = ERHILoadOp::Clear;
    pass.colors.push_back(color);
    commands->BeginRenderPass(pass);
    commands->SetPipeline(*pipeline);
    commands->Draw(3);
    commands->EndRenderPass();
    if (!commands->CheckError("material shading probe", error)) return false;
    commands.reset();
    device.PresentRendered();
    device.WaitIdle();

    std::vector<std::uint8_t> bytes;
    if (!ReadAsync(device, *target, bytes, error) ||
        bytes.size() != targetDesc.width * targetDesc.height * 4 * sizeof(float)) return false;
    const float roughness[] = {0.045f, 0.3f, 0.5f, 1.0f};
    static_assert(0.08f * 0.5f == 0.04f);
    for (int column = 0; column < targetDesc.width; ++column) {
        Material material;
        material.specular = float(column / 8) * 0.5f;
        material.baseColor = {0.6f, 0.2f, 0.8f};
        material.roughness = roughness[(column % 8) / 2];
        material.metallic = static_cast<float>(column % 2);
        material.ao = 0.35f;
        material.microOcclusion = 0.62f;
        const auto phong = ToPhong(material);
        const glm::vec3 peak = phong.ks * phong.microOcclusion * ((phong.shininess + 2.0f) / 8.0f);
        // Three closed forms for incident=2. At the peak pi*D=1/r^2.
        // Mirrored L,V at NoV=.5 have H=N and Schlick factor 1/32.
        // L=V at NoV=.25 gives H=V, VoH=1 and V-groove G=1/8.
        const float r2 = material.roughness * material.roughness;
        const float smooth = 1.f - material.roughness;
        const auto halfF = phong.ks + (glm::vec3(1.f) - phong.ks) / 32.f;
        const auto grazingF = phong.ks + (glm::vec3(1.f) - phong.ks) * (243.f / 1024.f);
        const float reflected = smooth * smooth * material.microOcclusion;
        const float denominator = (15.f + r2) / 16.f;
        const glm::vec4 expected[] = {{phong.kd, phong.shininess}, {phong.ks, phong.microOcclusion},
            {phong.ka, 0.0f}, {phong.km, 0.0f}, {peak, 0.0f},
            {peak * std::pow(0.995f, phong.shininess), 0.0f}, {1.0f, 1.0f, 0.0f, 0.0f},
            {2.f * phong.kd + phong.ks * (0.31f / r2), 0.f},
            {phong.kd + halfF * (0.62f / r2), 0.f},
            {0.5f * phong.kd + phong.ks * (0.155f * r2 / (denominator * denominator)), 0.f},
            {phong.ks * reflected, 0.f}, {halfF * reflected, 0.f}, {grazingF * reflected, 0.f},
            {glm::vec3(0.f), 0.f}, {(phong.kd + peak) * .25f, 0.f},
            {(phong.kd + peak) * (.25f * 225.f / 256.f), 0.f}};
        for (int row = 0; row < targetDesc.height; ++row) {
            float values[4];
            std::memcpy(values, bytes.data() + (row * targetDesc.width + column) * sizeof(values), sizeof(values));
            for (int channel = 0; channel < 4; ++channel) {
                const float want = expected[row][channel];
                // Check the default dielectric bit-for-bit on both CPU and GPU.
                const bool exact = row == 1 && channel < 3 && material.metallic == 0 && material.specular == 0.5f;
                if ((exact && (want != 0.04f || values[channel] != 0.04f)) ||
                    !(std::abs(values[channel] - want) <= 2e-5f * std::max(1.0f, std::abs(want)))) {
                    error = "Roughness " + std::to_string(material.roughness) + ", metallic " +
                        std::to_string(material.metallic) + ", specular " + std::to_string(material.specular) + ", row " + std::to_string(row) + ", channel " +
                        std::to_string(channel) + ": got " + std::to_string(values[channel]) +
                        ", expected " + std::to_string(want);
                    return false;
                }
            }
        }
    }
    std::cout << "Material shading GLSL vs C++: PASS (24 PBR inputs, exact default F0, peak and off-peak Phong, BRDF guards, 3 Cook-Torrance angles and RGB reflection weights)\n";
    return true;
}
struct FEditorDeletionTestAccess {
    static UWorld& Prepare(EditorEngine& editor) { editor.editorWorld_=new UWorld(); return *editor.editorWorld_; }
    static void SetPending(EditorEngine& editor, const std::shared_ptr<FViewportPickRequest>& pick) { editor.viewportPick_=pick; }
    static void Select(EditorEngine& editor, int index) { editor.SetSelection(index); }
    static bool Pick(EditorEngine& editor, const ACamera& camera, int x, int y, int width, int height, bool preserve = false) {
        return editor.PickActorAt(camera, x, y, width, height, preserve);
    }
    static void SetPickLocation(EditorEngine& editor, const ACamera& camera, int x, int y, int width, int height) {
        editor.pickCamera_ = camera; editor.pickX_ = x; editor.pickY_ = y;
        editor.pickWidth_ = width; editor.pickHeight_ = height;
    }
    static int Selected(const EditorEngine& editor) { return editor.selected_; }
    static void Apply(EditorEngine& editor) { editor.ApplyViewportPick(); }
    static std::filesystem::path RunPicker(EditorEngine& editor, const FFileDialog::Queue::Picker& picker) {
        editor.fileDialogs_.Request(17, &editor, false);
        editor.RunPendingFileDialog(picker);
        return editor.fileDialogs_.Consume(17, &editor);
    }
};

static void CheckFileDialogFrameBoundary(GLFWwindow* window, FVulkanDevice& device)
{
    assert(glfwGetWindowAttrib(window, GLFW_VISIBLE) == GLFW_FALSE);
    EditorEngine editor;
    StartRenderingThread(ERenderThreadMode::On, {});
    constexpr float clear[4] = {0.f, 0.f, 0.f, 1.f};
    std::atomic<bool> presented{false};
    int resizedWidth = 0, resizedHeight = 0;
    SubmitRenderingCommand("PickerTestBeginAndPresent", [&] {
        assert(device.BeginFrame() && device.CurrentFrameCommandBuffer());
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        device.ClearAndPresent(clear);
        presented = device.CurrentFrameCommandBuffer() == VK_NULL_HANDLE;
    });
    const auto canceled = FEditorDeletionTestAccess::RunPicker(editor, [&](bool lua) {
        assert(!lua && presented.load());
        glfwSetWindowSize(window, 160, 96);
        glfwPollEvents();
        glfwGetFramebufferSize(window, &resizedWidth, &resizedHeight);
        return std::filesystem::path{};
    });
    assert(canceled.empty());
    SubmitRenderingCommand("PickerTestPresentAfterResize", [&] {
        device.RequestResize(resizedWidth, resizedHeight);
        assert(device.BeginFrame());
        assert(device.BackbufferTexture()->Desc().width == resizedWidth &&
               device.BackbufferTexture()->Desc().height == resizedHeight);
        device.ClearAndPresent(clear);
    });
    StopRenderingThread();
    glfwSetWindowSize(window, 64, 64);
    glfwPollEvents();
    device.RequestResize(64, 64);
    assert(device.ValidationMessageCount() == 0);
    std::cout << "File dialog boundary waits for Vulkan Present before hidden resize: PASS\n";
}

static void CheckPicking(FRHIDevice& device, FVulkanDevice* vk, GLFWwindow* glWindow, bool threaded) {
    constexpr int width=65, height=49;
    if (!vk) SetActiveRenderTargetContextGeneration(device.ContextGeneration());
    if (!vk) std::cout << "GL picking renderer=" << reinterpret_cast<const char*>(glGetString(GL_RENDERER)) << '\n';
    auto mesh=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(1.f)));
    EditorEngine editor;
    UWorld& world=FEditorDeletionTestAccess::Prepare(editor);
    for (int i=0;i<2;++i) {
        auto* actor=new AActor(); auto* component=new UMeshComponent(); component->mesh=mesh.get();
        actor->SetMesh(component); actor->SetActorLocation(i ? glm::vec3(1.4f,.9f,-2.f) : glm::vec3(0,0,0)); world.Spawn(actor);
    }
    auto& camera=world.GetCamera(); camera.eye={0,0,5}; camera.SetOrientation(0,-7.f); camera.SetFOV(60.f,float(width)/height);
    auto* threadVar=FConsoleManager::Get().RegisterConsoleVariable("r.RenderThread",1,"Render thread mode");
    threadVar->Set(threaded ? "1" : "0");
    if (threaded) {
        StartRenderingThread(threadVar->GetInt() ? ERenderThreadMode::On : ERenderThreadMode::Off,
            glWindow ? std::function<void()>([glWindow] { glfwMakeContextCurrent(glWindow); }) : std::function<void()>());
        assert(IsRenderingThreadRunning() && threadVar->GetInt()==1);
    }
    FSceneRenderer renderer(device); renderer.Init();
    FRenderTarget target;
    SubmitRenderingCommand("PickingTestTarget", [&] { target=FRenderTarget::TextureViewport(device,width,height,device.ContextGeneration()); });
    FlushRenderingCommands(); assert(target.IsValid());
    FRenderFeatures features; features.shadows=false; FRenderQuality quality; FBackendSelection backend;
    const int xs[]={0,12,32,46,52,64}, ys[]={2,10,17,27,38};
    FRHIReadbackStats before, after;
    SubmitRenderingCommand("PickingTestStats", [&] { before=device.ReadbackStats(); }); FlushRenderingCommands();
    const auto frame=[&](const std::shared_ptr<FViewportPickRequest>& pick, bool flush, int shading = 2) {
        renderer.QueuePick(pick);
        SubmitRenderingCommand("PickingTestBegin", [vk,threaded] {
            assert(IsInRenderingThread() && (!threaded || !IsInGameThread()));
            if(vk) assert(vk->BeginFrame());
        });
        assert(renderer.Render(world,camera,target,features,quality,backend,0,nullptr,shading));
        SubmitRenderingCommand("PickingTestPresent", [&,flush] { if(vk) vk->PresentRendered(); if(flush) device.FlushReadbacks(); });
        FlushRenderingCommands();
    };
    bool sawBackground=false, sawFirst=false, sawSecond=false, flipRejected=false;
    int flipX = -1, flipY = -1; std::uintptr_t flipExpected = 0;
    std::cerr << "[PickingTest] begin grid " << (vk ? "Vulkan" : "GL") << " threaded=" << threaded << std::endl;
    for(int y:ys) for(int x:xs) {
        auto pick=std::make_shared<FViewportPickRequest>();
        // The viewport is offset inside the window, with logical-to-pixel scale represented by these ratios.
        const float imageX=173.f, imageY=91.f, scale=1.5f;
        const float mouseX=imageX+(x+.5f)*scale, mouseY=imageY+(y+.5f)*scale;
        pick->x=(mouseX-imageX)/(width*scale); pick->y=(mouseY-imageY)/(height*scale);
        pick->worldId=world.RenderHistoryId;
        frame(pick,true);
        assert(pick->ready.load(std::memory_order_acquire) && pick->ok);
        FEditorDeletionTestAccess::Pick(editor,camera,x,height-1-y,width,height);
        const int index = FEditorDeletionTestAccess::Selected(editor);
        const auto expected = index < 0 ? std::uintptr_t(0) : reinterpret_cast<std::uintptr_t>(world.GetScene().Actors[index]);
        FEditorDeletionTestAccess::Pick(editor,camera,x,y,width,height);
        const int flippedIndex = FEditorDeletionTestAccess::Selected(editor);
        const auto flipped = flippedIndex < 0 ? std::uintptr_t(0) : reinterpret_cast<std::uintptr_t>(world.GetScene().Actors[flippedIndex]);
        if (expected != flipped && flipX < 0) { flipX=x; flipY=y; flipExpected=expected; }
        sawBackground |= expected==0;
        sawFirst |= expected==reinterpret_cast<std::uintptr_t>(world.GetScene().Actors[0]);
        sawSecond |= expected==reinterpret_cast<std::uintptr_t>(world.GetScene().Actors[1]);
        if(pick->owner!=expected) { std::cerr << "pick mismatch " << x << "," << y << " gpu=" << pick->owner << " cpu=" << expected << '\n'; std::abort(); }
    }
    assert(flipX >= 0);
    auto injectedFlip = std::make_shared<FViewportPickRequest>();
    injectedFlip->x = (flipX+.5f)/width;
    injectedFlip->y = (height-1-flipY+.5f)/height;
    injectedFlip->worldId = world.RenderHistoryId;
    frame(injectedFlip,true);
    flipRejected = injectedFlip->ready.load(std::memory_order_acquire) && injectedFlip->ok &&
        injectedFlip->owner != flipExpected;
    assert(flipRejected);
    camera.orthographic=true; camera.orthoHeight=5.f; camera.SetFOV(60.f,float(width)/height);
    bool orthoFlip=false, orthoHit=false;
    for (int y : ys) for (int x : xs) {
        auto pick=std::make_shared<FViewportPickRequest>();
        pick->x=(x+.5f)/width; pick->y=(y+.5f)/height; pick->worldId=world.RenderHistoryId;
        frame(pick,true);
        assert(pick->ready.load(std::memory_order_acquire) && pick->ok);
        FEditorDeletionTestAccess::Pick(editor,camera,x,height-1-y,width,height);
        int index=FEditorDeletionTestAccess::Selected(editor);
        const auto expected=index<0 ? std::uintptr_t(0) : reinterpret_cast<std::uintptr_t>(world.GetScene().Actors[index]);
        FEditorDeletionTestAccess::Pick(editor,camera,x,y,width,height);
        index=FEditorDeletionTestAccess::Selected(editor);
        const auto flipped=index<0 ? std::uintptr_t(0) : reinterpret_cast<std::uintptr_t>(world.GetScene().Actors[index]);
        assert(pick->owner==expected); orthoHit |= expected!=0; orthoFlip |= expected!=flipped;
    }
    assert(orthoHit && orthoFlip);
    camera.orthographic=false; camera.SetFOV(60.f,float(width)/height);
    std::cerr << "[PickingTest] grid done " << (vk ? "Vulkan" : "GL") << " threaded=" << threaded << std::endl;
    if (threaded) {
        auto first=std::make_shared<FViewportPickRequest>();
        first->x=32.5f/width; first->y=24.5f/height; first->worldId=world.RenderHistoryId;
        FEditorDeletionTestAccess::Select(editor,1); FEditorDeletionTestAccess::SetPickLocation(editor,camera,32,height-1-24,width,height);
        FEditorDeletionTestAccess::SetPending(editor,first);
        frame(first,false);
        assert(first->submitted.load(std::memory_order_acquire) && !first->ready.load(std::memory_order_acquire));
        auto second=std::make_shared<FViewportPickRequest>();
        second->x=.5f/width; second->y=.5f/height; second->worldId=world.RenderHistoryId;
        FEditorDeletionTestAccess::SetPickLocation(editor,camera,0,height-1,width,height);
        FEditorDeletionTestAccess::SetPending(editor,second); renderer.QueuePick(second);
        SubmitRenderingCommand("PickingTestFirstCompletion", [&] {
            assert(IsInRenderingThread() && !IsInGameThread()); device.FlushReadbacks();
        }); FlushRenderingCommands();
        assert(first->ready.load(std::memory_order_acquire) && first->ok &&
               first->owner==reinterpret_cast<std::uintptr_t>(world.GetScene().Actors[0]));
        assert(!second->ready.load(std::memory_order_acquire));
        FEditorDeletionTestAccess::Apply(editor);
        assert(FEditorDeletionTestAccess::Selected(editor)==1);
        frame(second,true);
        assert(second->ready.load(std::memory_order_acquire) && second->ok && second->owner==0);
        FEditorDeletionTestAccess::Apply(editor);
        assert(FEditorDeletionTestAccess::Selected(editor)==-1);
        auto late = std::make_shared<FViewportPickRequest>();
        late->x=32.5f/width; late->y=24.5f/height; late->worldId=world.RenderHistoryId;
        FEditorDeletionTestAccess::SetPickLocation(editor,camera,32,height-1-24,width,height);
        FEditorDeletionTestAccess::SetPending(editor,late); frame(late,false);
        FEditorDeletionTestAccess::Select(editor,1);
        SubmitRenderingCommand("PickingTestLateCompletion", [&] { device.FlushReadbacks(); }); FlushRenderingCommands();
        FEditorDeletionTestAccess::Apply(editor);
        assert(FEditorDeletionTestAccess::Selected(editor)==1);
        std::cout << (vk ? "Vulkan" : "GL") << " in-flight click superseded: PASS\n";
    }
    // The alpha pane is absent from opaque Identity, so the game-thread merge
    // must choose it over both sky and an opaque wall.
    auto* pane = new AActor(); auto* paneMesh = new UMeshComponent();
    paneMesh->mesh = mesh.get(); paneMesh->hasMaterialOverride = true;
    paneMesh->materialOverride.blendMode = EMaterialBlendMode::Translucent;
    paneMesh->materialOverride.opacity = .5f; paneMesh->materialOverride.rayTracedGlass = false;
    pane->SetMesh(paneMesh); pane->SetActorScale({.42f,.42f,.03f}); world.Spawn(pane);
    auto pickPane = [&](glm::vec3 position, std::uintptr_t opaqueOwner) {
        pane->SetActorLocation(position);
        world.SendAllEndOfFrameUpdates();
        const auto offset = position - camera.eye;
        const float depth = glm::dot(offset, -camera.w);
        const float projectionScale = camera.orthographic ? 1.f : camera.d / depth;
        const float sx = projectionScale * glm::dot(offset,camera.u);
        const float sy = projectionScale * glm::dot(offset,camera.v);
        const int x = static_cast<int>((sx-camera.l)/(camera.r-camera.l)*width);
        const int top = height-1-static_cast<int>((sy-camera.b)/(camera.t-camera.b)*height);
        assert(x >= 0 && x < width && top >= 0 && top < height);
        for (const int shading : {2,3}) {
            auto pick=std::make_shared<FViewportPickRequest>();
            pick->x=(x+.5f)/width; pick->y=(top+.5f)/height; pick->worldId=world.RenderHistoryId;
            FEditorDeletionTestAccess::SetPickLocation(editor,camera,x,height-1-top,width,height);
            FEditorDeletionTestAccess::SetPending(editor,pick);
            frame(pick,true,shading); assert(pick->ready.load(std::memory_order_acquire) && pick->ok && pick->owner==opaqueOwner);
            FEditorDeletionTestAccess::Apply(editor);
            if (FEditorDeletionTestAccess::Selected(editor) != 2) {
                std::cerr << "Expected alpha pane at " << x << ',' << top << " ortho=" << camera.orthographic
                          << " over opaque=" << bool(opaqueOwner) << " selected=" << FEditorDeletionTestAccess::Selected(editor) << '\n';
                std::abort();
            }
        }
        // Flat and Gouraud share the editor's CPU picking path.
        for (int shading : {0,1}) {
            (void)shading;
            FEditorDeletionTestAccess::Pick(editor,camera,x,height-1-top,width,height);
            assert(FEditorDeletionTestAccess::Selected(editor)==2);
        }
        return glm::ivec2(x,height-1-top);
    };
    pickPane(camera.eye-camera.w*3.f-camera.u*1.8f,0);
    const auto wallPixel=pickPane(camera.eye+(glm::vec3(0)-camera.eye)*.6f,
        reinterpret_cast<std::uintptr_t>(world.GetScene().Actors[0]));
    pane->SetActorLocation(camera.eye+(glm::vec3(0)-camera.eye)*1.3f);
    auto behind = std::make_shared<FViewportPickRequest>();
    behind->x=(wallPixel.x+.5f)/width; behind->y=(height-1-wallPixel.y+.5f)/height;
    behind->worldId=world.RenderHistoryId;
    FEditorDeletionTestAccess::SetPickLocation(editor,camera,wallPixel.x,wallPixel.y,width,height);
    FEditorDeletionTestAccess::SetPending(editor,behind); frame(behind,true);
    FEditorDeletionTestAccess::Apply(editor);
    assert(FEditorDeletionTestAccess::Selected(editor)==0);
    pane->SetActorLocation(camera.eye+(glm::vec3(0)-camera.eye)*.6f);
    paneMesh->MaxDrawDistance = .1f;
    assert(FEditorDeletionTestAccess::Pick(editor,camera,wallPixel.x,wallPixel.y,width,height));
    assert(FEditorDeletionTestAccess::Selected(editor)==0);
    FEditorDeletionTestAccess::Select(editor,1);
    assert(!FEditorDeletionTestAccess::Pick(editor,camera,0,height-1,width,height,true));
    assert(FEditorDeletionTestAccess::Selected(editor)==1);
    std::cout << "Alpha pane over sky and wall, distance and empty material drop PASS\n";

    FScene paneScene;
    paneMesh->SetVisible(false);
    pane->SetActorScale(glm::vec3(1.f));
    auto& secondary = pane->AddComponent<UMeshComponent>();
    secondary.AttachTo(pane->GetRootComponent());
    secondary.mesh = mesh.get();
    secondary.SetRelativeScale({.42f, .42f, .03f});
    secondary.hasMaterialOverride = true;
    secondary.materialOverride = paneMesh->materialOverride;
    secondary.MaxDrawDistance = .1f;
    world.SetRenderScene(&paneScene);
    camera.orthographic = true;
    camera.SetFOV(60.f, float(width) / height);
    const auto overWall = glm::dot(-camera.eye, camera.v) * camera.v + .5f * camera.u;
    const auto inFront = camera.eye - camera.w * 2.f;
    pickPane(inFront - camera.u * 1.8f, 0);
    pickPane(inFront + overWall, reinterpret_cast<std::uintptr_t>(world.GetScene().Actors[0]));
    world.SetRenderScene(nullptr);
    pane->SetActorScale({.42f,.42f,.03f});
    paneMesh->SetVisible(true);
    secondary.SetVisible(false);
    camera.orthographic = false;
    camera.SetFOV(60.f, float(width) / height);

    // The identity buffer must follow a landscape's geometry revision.
    while(!world.GetScene().Actors.empty()) world.Destroy(world.GetScene().Actors.back());
    auto* terrainActor=new AActor; auto* terrain=new ULandscapeComponent; terrainActor->SetMesh(terrain);
    terrainActor->SetActorLocation({-3.5f,0.f,-3.5f}); world.Spawn(terrainActor);
    camera.eye={0,7,9}; camera.SetOrientation(0,-35); camera.SetFOV(60.f,float(width)/height);
    auto rayAt=[&](int x,int top) {
        const float sx=camera.l+(camera.r-camera.l)*(x+.5f)/width;
        const float sy=camera.b+(camera.t-camera.b)*(height-1-top+.5f)/height;
        return URay(camera.eye,glm::normalize(-camera.d*camera.w+sx*camera.u+sy*camera.v));
    };
    std::vector<unsigned char> flat(width*height), raised(width*height);
    auto hitMap=[&](std::vector<unsigned char>& map) {
        terrain->mesh->BuildBVH();
        for(int y=0;y<height;++y) for(int x=0;x<width;++x) {
            float t,u,v; int tri; map[y*width+x]=terrain->intersect(rayAt(x,y),t,tri,u,v) ? 1 : 0;
        }
    };
    hitMap(flat); terrain->SetHeight(3,3,12.f); hitMap(raised);
    int targetX=-1,targetY=-1;
    for(int y=1;y<height-1 && targetX<0;++y) for(int x=1;x<width-1 && targetX<0;++x) {
        bool stable=true; for(int dy=-1;dy<=1;++dy) for(int dx=-1;dx<=1;++dx)
            stable &= !flat[(y+dy)*width+x+dx] && raised[(y+dy)*width+x+dx];
        if(stable) { targetX=x; targetY=y; }
    }
    assert(targetX>=0); terrain->SetHeight(3,3,0.f);
    for(int step=0;step<2;++step) {
        if(step) terrain->SetHeight(3,3,12.f);
        auto pick=std::make_shared<FViewportPickRequest>(); pick->x=(targetX+.5f)/width; pick->y=(targetY+.5f)/height; pick->worldId=world.RenderHistoryId;
        frame(pick,true); const auto expected=step ? reinterpret_cast<std::uintptr_t>(terrainActor) : std::uintptr_t(0);
        assert(pick->ready.load(std::memory_order_acquire) && pick->ok && pick->owner==expected);
    }
    std::cout << (vk ? "Vulkan" : "GL") << " landscape silhouette identity after edit: PASS\n";
    {
        ULandscapeComponent editing; FRHIMeshUploadAdapter adapter; adapter.SetDevice(&device); UGPUMeshCache cache(adapter);
        SubmitRenderingCommand("LandscapeRangeInitial",[&]{ cache.Acquire(*editing.mesh,device.ContextGeneration()); }); FlushRenderingCommands();
        std::vector<FPatchVertex> patch; std::vector<uint32_t> patchIndices; editing.mesh->BuildPatchGeometry(patch,patchIndices);
        SubmitRenderingCommand("LandscapePatchInitial",[&]{ auto* data=editing.mesh->RenderData();
            data->patchVertices=device.CreateBuffer(ERHIBufferUsage::Vertex,patch.data(),patch.size()*sizeof(FPatchVertex));
            data->patchIndices=device.CreateBuffer(ERHIBufferUsage::Index,patchIndices.data(),patchIndices.size()*sizeof(uint32_t));
            assert(data->patchVertices && data->patchIndices); }); FlushRenderingCommands();
        const auto beforeUpload=cache.Stats(); editing.SetHeight(3,3,2.f);
        SubmitRenderingCommand("LandscapeRangeEdit",[&]{ cache.Acquire(*editing.mesh,device.ContextGeneration()); }); FlushRenderingCommands();
        const auto afterUpload=cache.Stats();
        assert(afterUpload.rangeReuploads==beforeUpload.rangeReuploads+1 && afterUpload.indexBytesUploaded==beforeUpload.indexBytesUploaded &&
               afterUpload.vertexBytesUploaded>beforeUpload.vertexBytesUploaded &&
               afterUpload.vertexBytesUploaded-beforeUpload.vertexBytesUploaded<editing.mesh->vertices.size()*sizeof(Vertex) &&
               afterUpload.patchBytesUploaded>beforeUpload.patchBytesUploaded && editing.mesh->RenderData()->patchIndices);
        std::cout << (vk ? "Vulkan" : "GL") << " landscape range upload bytes=" << afterUpload.vertexBytesUploaded-beforeUpload.vertexBytesUploaded
                  << " patch_bytes=" << afterUpload.patchBytesUploaded-beforeUpload.patchBytesUploaded << " indices=0 PASS\n";
        SubmitRenderingCommand("LandscapeRangeCleanup",[&]{ cache.Clear(); }); FlushRenderingCommands();
    }
    SubmitRenderingCommand("PickingTestStats", [&] { after=device.ReadbackStats(); }); FlushRenderingCommands();
    assert(sawBackground && sawFirst && sawSecond && flipRejected);
    std::cout << "Picking vertical-flip negative control PASS\n";
    assert(after.regionRequests-before.regionRequests==(threaded ? 75u : 72u) && after.fullTextureRequests==before.fullTextureRequests);
    if (vk) {
        while (!world.GetScene().Actors.empty()) world.Destroy(world.GetScene().Actors.back());
        if (!threaded) {
            camera.eye = {0, 0, 0};
            camera.SetOrientation(0, 0);
            camera.orthographic = true;
            camera.SetFOV(60.f, float(width) / height);
            const auto addPane = [&](glm::vec3 position, glm::vec3 color) {
                auto* actor = new AActor();
                auto* component = new UMeshComponent();
                component->mesh = mesh.get();
                component->hasMaterialOverride = true;
                component->materialOverride.blendMode = EMaterialBlendMode::Translucent;
                component->materialOverride.opacity = .5f;
                component->materialOverride.baseColor = color;
                component->materialOverride.emissive = color;
                component->materialOverride.rayTracedGlass = false;
                actor->SetMesh(component);
                actor->SetActorScale({8.f, 1.f, .02f});
                actor->SetActorLocation(position);
                world.Spawn(actor);
                return actor;
            };
            auto* nearPane = addPane({0.f, 0.f, -2.f}, {1.f, 0.f, 0.f});
            auto* farPane = addPane({0.f, 0.f, -3.f}, {0.f, 0.f, 1.f});
            const auto sampleOverlap = [&] {
                frame(nullptr, true);
                std::vector<std::uint8_t> bytes;
                std::string error;
                assert(ReadAsync(device, *target.ColorResource(), bytes, error) && bytes.size() == width * height * 3);
                const auto center = ((height / 2) * width + width / 2) * 3;
                return std::array<std::uint8_t, 3>{bytes[center], bytes[center + 1], bytes[center + 2]};
            };
            const auto aligned = sampleOverlap();
            nearPane->SetActorLocation({3.f, 0.f, -2.f});
            const auto offset = sampleOverlap();
            nearPane->SetActorLocation({0.f, 0.f, -4.f});
            const auto reversed = sampleOverlap();
            assert(aligned[0] > aligned[2] && reversed[0] < reversed[2]);
            for (size_t channel = 0; channel < aligned.size(); ++channel)
                assert(std::abs(int(aligned[channel]) - int(offset[channel])) <= 1);
            world.Destroy(nearPane);
            world.Destroy(farPane);
            camera.orthographic = false;
            std::cout << "Orthographic transparency order survives a lateral pivot shift: PASS\n";
        }

        // Exercise actual rendering across repeated replacements of one disk path.
        FScene scene; world.SetRenderScene(&scene);
        const auto path = std::filesystem::temp_directory_path() / ("vulkan-reimport-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".mesh");
        auto source = std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(1.f)));
        assert(source && source->SaveBinary(path.string().c_str()));
        const std::string ref = path.string();
        auto* oldActor = new AActor(); auto* oldComponent = new UMeshComponent();
        oldComponent->mesh = UMesh::Resolve(ref); oldActor->SetMesh(oldComponent); world.Spawn(oldActor);
        std::weak_ptr<UMesh> oldMesh = oldComponent->mesh.Owner();
        auto* changingActor = new AActor(); auto* changing = new UMeshComponent();
        changing->mesh = oldComponent->mesh; changingActor->SetMesh(changing);
        changingActor->SetActorLocation({1.6f, 0.f, 0.f}); world.Spawn(changingActor);
        camera.eye={0,0,5}; camera.SetOrientation(0,0); camera.SetFOV(60.f,float(width)/height);
        std::vector<std::weak_ptr<UMesh>> retired;
        const auto releasesBefore = vk->RetiredBufferReleaseCount();
        for (int i=0; i<12; ++i) {
            UMesh::InvalidateResolved(ref);
            changing->mesh = UMesh::Resolve(ref); assert(changing->mesh);
            changing->MarkRenderStateDirty(); world.SendAllEndOfFrameUpdates();
            retired.emplace_back(changing->mesh.Owner());
            auto pick=std::make_shared<FViewportPickRequest>();
            pick->x=32.5f/width; pick->y=24.5f/height; pick->worldId=world.RenderHistoryId;
            frame(pick,true);
            assert(pick->ready && pick->ok && pick->owner == reinterpret_cast<std::uintptr_t>(oldActor));
            assert(!oldMesh.expired());
            size_t live = 0; for (const auto& item : retired) if (!item.expired()) ++live;
            assert(live <= 2);
        }
        auto pending=std::make_shared<FViewportPickRequest>();
        pending->x=32.5f/width; pending->y=24.5f/height; pending->worldId=world.RenderHistoryId;
        frame(pending,false);
        VkBuffer oldVertex = VK_NULL_HANDLE, oldIndex = VK_NULL_HANDLE;
        std::uint64_t inFlight = 0;
        SubmitRenderingCommand("InspectOldMesh", [&] {
            auto* data = oldComponent->mesh->RenderData(); assert(data && data->vertexBuffer && data->indexBuffer);
            oldVertex = FVulkanRetirementTestAccess::Handle(*vk, *data->vertexBuffer);
            oldIndex = FVulkanRetirementTestAccess::Handle(*vk, *data->indexBuffer);
            inFlight = vk->CurrentFrameRetireSerial();
            assert(oldVertex && oldIndex && inFlight > vk->CompletedFrameSerial());
        });
        FlushRenderingCommands();
        world.Destroy(oldActor); world.Destroy(changingActor); UMesh::InvalidateResolved(ref);
        FlushRenderingCommands(); // Last mesh owner can be released by RemovePrimitive.
        assert(oldMesh.expired());
        std::uint64_t submitted = 0;
        SubmitRenderingCommand("RetirementFrameBegin", [&] { assert(vk->BeginFrame()); submitted = vk->CurrentFrameRetireSerial(); });
        FlushRenderingCommands();
        assert(renderer.Render(world,camera,target,features,quality,backend,0,nullptr,2));
        SubmitRenderingCommand("RetirementCollectBeforeFence", [&] {
            assert(inFlight > vk->CompletedFrameSerial());
            assert(FVulkanRetirementTestAccess::Pending(*vk, oldVertex) && FVulkanRetirementTestAccess::Pending(*vk, oldIndex));
            FVulkanRetirementTestAccess::Collect(*vk);
            assert(FVulkanRetirementTestAccess::Pending(*vk, oldVertex) && FVulkanRetirementTestAccess::Pending(*vk, oldIndex));
            vk->PresentRendered();
        });
        FlushRenderingCommands();
        for (int i=0; i<3; ++i) {
            auto pick=std::make_shared<FViewportPickRequest>(); pick->worldId=world.RenderHistoryId;
            frame(pick,true);
        }
        SubmitRenderingCommand("RetirementCollectAfterFence", [&] {
            vk->WaitIdle(); FVulkanRetirementTestAccess::Collect(*vk);
            assert(vk->CompletedFrameSerial() >= submitted && vk->CompletedFrameSerial() >= inFlight &&
                   vk->RetiredBufferReleaseCount() > releasesBefore);
            assert(!FVulkanRetirementTestAccess::Pending(*vk, oldVertex) && !FVulkanRetirementTestAccess::Pending(*vk, oldIndex));
        });
        FlushRenderingCommands();
        for (const auto& item : retired) assert(item.expired());
        std::filesystem::remove(path);
        world.SetRenderScene(nullptr); FlushRenderingCommands();
        std::cout << "Vulkan repeated mesh reimport and fenced retirement thread=" << (threaded ? 1 : 0) << " PASS\n";
    }
    target.Release(); renderer.Shutdown();
    std::cerr << "[PickingTest] released " << (vk ? "Vulkan" : "GL") << " threaded=" << threaded << std::endl;
    if (threaded) { StopRenderingThread(); threadVar->Set("0"); }
    std::cout << (vk ? "Vulkan" : "GL") << " picking grid thread=" << (threaded ? 1 : 0) << ", odd viewport, offset and empty corners: PASS\n";
}

static void CheckReadbackOrder(FRHIDevice& device, bool gl) {
    const std::uint8_t rows[]={255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255,
        255,255,255,255, 0,0,255,255, 0,255,0,255, 255,0,0,255};
    std::uint8_t input[32];
    std::memcpy(input,rows,32);
    if(gl) { std::memcpy(input,rows+16,16); std::memcpy(input+16,rows,16); }
    FRHITextureDesc desc; desc.width=4; desc.height=2; desc.initialData=input;
    auto texture=device.CreateTexture(desc); assert(texture);
    const auto beforeRegion=device.ReadbackStats();
    int regionCalls=0; FRHIReadbackResult region;
    assert(device.ReadbackTextureRegion(*texture,1,0,2,2,[&](FRHIReadbackResult&& r) { ++regionCalls; region=std::move(r); }));
    device.FlushReadbacks();
    const std::uint8_t expectedRegion[]={0,255,0,255, 0,0,255,255, 0,0,255,255, 0,255,0,255};
    assert(regionCalls==1 && region.ok && region.bytes.size()==sizeof(expectedRegion) &&
           std::memcmp(region.bytes.data(),expectedRegion,sizeof(expectedRegion))==0);
    const auto afterRegion=device.ReadbackStats();
    assert(afterRegion.regionRequests==beforeRegion.regionRequests+1 && afterRegion.fullTextureRequests==beforeRegion.fullTextureRequests);
    int calls=0; FRHIReadbackResult result;
    assert(device.ReadbackTexture(*texture,[&](FRHIReadbackResult&& r){ ++calls; result=std::move(r); }));
    assert(calls==0); texture.reset(); device.FlushReadbacks();
    assert(calls==1 && result.ok && result.bytes.size()==32 && std::memcmp(result.bytes.data(),rows,32)==0);
    device.PumpReadbacks(); assert(calls==1);
    const std::uint8_t rgb[]={10,20,30,200,150,100};
    desc.width=2; desc.height=1; desc.format=ERHIPixelFormat::RGB8; desc.initialData=rgb;
    texture=device.CreateTexture(desc); assert(texture);
    std::vector<std::uint8_t> packed; std::string error;
    assert(ReadAsync(device,*texture,packed,error) && packed.size()==sizeof(rgb) && std::memcmp(packed.data(),rgb,sizeof(rgb))==0);
    if(gl) {
        auto external=device.RegisterExternalTexture(desc,texture->NativeHandle()); assert(external);
        assert(ReadAsync(device,*external,packed,error) && packed.size()==sizeof(rgb) && std::memcmp(packed.data(),rgb,sizeof(rgb))==0);
        auto invalidDesc=desc; invalidDesc.width=-1;
        auto invalid=device.RegisterExternalTexture(invalidDesc,texture->NativeHandle()); int invalidCalls=0;
        assert(!device.ReadbackTexture(*invalid,[&](FRHIReadbackResult&& r){++invalidCalls;assert(!r.ok && !r.error.empty());}));
        device.PumpReadbacks(); assert(invalidCalls==1);
    }
    const float floats[]={1.f,.5f,.25f,2.f,0.f,.125f};
    const std::uint16_t half[]={glm::packHalf1x16(1.f),glm::packHalf1x16(.5f),glm::packHalf1x16(.25f),glm::packHalf1x16(2.f),glm::packHalf1x16(0.f),glm::packHalf1x16(.125f)};
    desc.format=ERHIPixelFormat::RGB16F; desc.initialData=floats;
    texture=device.CreateTexture(desc); assert(texture);
    assert(ReadAsync(device,*texture,packed,error) && packed.size()==sizeof(half) && std::memcmp(packed.data(),half,sizeof(half))==0);
    if(gl) {
        desc={}; desc.width=desc.height=2; desc.cube=true;
        texture=device.CreateTexture(desc); assert(texture);
        glBindTexture(GL_TEXTURE_CUBE_MAP,texture->NativeHandle());
        for(unsigned face=0;face<6;++face) {
            const std::uint8_t pixels[]={static_cast<std::uint8_t>(face),0,0,255, static_cast<std::uint8_t>(face),0,0,255,
                static_cast<std::uint8_t>(face),255,0,255, static_cast<std::uint8_t>(face),255,0,255};
            glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X+face,0,0,0,2,2,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
        }
        assert(ReadAsync(device,*texture,packed,error) && packed.size()==96);
        for(unsigned face=0;face<6;++face) {
            assert(packed[face*16]==face && packed[face*16+1]==255);
            assert(packed[face*16+8]==face && packed[face*16+9]==0);
        }
    }
    std::cout << (gl ? "GL" : "Vulkan") << " ReadbackOrder and OutlivesTexture: PASS\n";
}
static void CheckVulkanBackbuffer(FVulkanDevice& device) {
    assert(device.BeginFrame()); auto* target=device.BackbufferTexture(); assert(target);
    const auto& desc=target->Desc(); const VkCommandBuffer commandBuffer=device.CurrentFrameCommandBuffer(); assert(commandBuffer);
    auto commands=device.CreateCommandList(); assert(commands);
    commands->Transition(*target,ERHIAccess::Undefined,ERHIAccess::RenderTarget);
    FRHIRenderPassDesc pass; pass.width=desc.width; pass.height=desc.height;
    FRHIColorAttachment color; color.texture=target; color.load=ERHILoadOp::Clear; color.clear={1,0,0,1}; pass.colors.push_back(color);
    commands->BeginRenderPass(pass);
    VkClearAttachment blue{}; blue.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT; blue.colorAttachment=0; blue.clearValue.color.float32[2]=1.f; blue.clearValue.color.float32[3]=1.f;
    VkClearRect rect{}; rect.rect.offset={0,desc.height/2}; rect.rect.extent={static_cast<uint32_t>(desc.width),static_cast<uint32_t>(desc.height-desc.height/2)}; rect.layerCount=1;
    vkCmdClearAttachments(commandBuffer,1,&blue,1,&rect);
    commands->EndRenderPass(); commands.reset();
    int calls=0; FRHIReadbackResult result;
    assert(device.RequestBackbufferReadback([&](FRHIReadbackResult&& r){++calls;result=std::move(r);}));
    device.PresentRendered(); device.FlushReadbacks();
    assert(calls==1 && result.ok && result.format==ERHIPixelFormat::RGBA8 && result.bytes.size()==static_cast<size_t>(desc.width)*desc.height*4);
    assert(result.bytes[0]==255 && result.bytes[1]==0 && result.bytes[2]==0 && result.bytes[3]==255);
    const auto bottom=static_cast<size_t>(desc.height-1)*desc.width*4;
    assert(result.bytes[bottom]==0 && result.bytes[bottom+1]==0 && result.bytes[bottom+2]==255 && result.bytes[bottom+3]==255);
    device.PumpReadbacks(); assert(calls==1);
    std::cout << "Vulkan backbuffer rows and callback: PASS\n";
}
static void CheckGLBackbuffer(FOpenGLDevice& device) {
    glBindFramebuffer(GL_FRAMEBUFFER,0); glViewport(0,0,16,16); glEnable(GL_SCISSOR_TEST);
    glScissor(0,0,16,8); glClearColor(0,0,1,1); glClear(GL_COLOR_BUFFER_BIT);
    glScissor(0,8,16,8); glClearColor(1,0,0,1); glClear(GL_COLOR_BUFFER_BIT); glDisable(GL_SCISSOR_TEST);
    int calls=0; FRHIReadbackResult result;
    assert(device.RequestBackbufferReadback([&](FRHIReadbackResult&& r){++calls;result=std::move(r);}));
    device.CapturePendingBackbuffer(16,16); device.PumpReadbacks();
    assert(calls==1 && result.ok && result.bytes.size()==16*16*4);
    assert(result.bytes[0]==255 && result.bytes[1]==0 && result.bytes[2]==0 && result.bytes[3]==255);
    const auto bottom=15*16*4; assert(result.bytes[bottom]==0 && result.bytes[bottom+1]==0 && result.bytes[bottom+2]==255 && result.bytes[bottom+3]==255);
    device.PumpReadbacks(); assert(calls==1);
    std::cout << "GL backbuffer rows and callback: PASS\n";
}
static void CheckReadbackFrames(FVulkanDevice& device) {
    const float clear[4]={0,0,0,1};
    {
        FRHITextureDesc undefined; undefined.width=undefined.height=1;
        auto image=device.CreateTexture(undefined); assert(image);
        int calls=0; FRHIReadbackResult failure;
        assert(!device.ReadbackTexture(*image,[&](FRHIReadbackResult&& r){++calls;failure=std::move(r);}));
        assert(calls==0); device.PumpReadbacks(); assert(calls==1 && !failure.ok && !failure.error.empty());
    }
    auto before=device.ReadbackStats();
    for(int i=0;i<100;++i) { assert(device.BeginFrame()); device.ClearAndPresent(clear); }
    auto after=device.ReadbackStats();
    assert(before.requests==after.requests && before.stagingAllocations==after.stagingAllocations && before.copies==after.copies);
    FRHITextureDesc desc; desc.width=4; desc.height=2; desc.renderTarget=true;
    auto texture=device.CreateTexture(desc); assert(texture); assert(device.BeginFrame());
    auto commands=device.CreateCommandList(); FRHIRenderPassDesc pass; pass.width=4; pass.height=2;
    FRHIColorAttachment color; color.texture=texture.get(); color.load=ERHILoadOp::Clear; color.clear={.25f,.5f,.75f,1.f}; pass.colors.push_back(color);
    commands->BeginRenderPass(pass); commands->EndRenderPass(); commands.reset();
    int calls=0; FRHIReadbackResult result; before=device.ReadbackStats();
    assert(device.ReadbackTexture(*texture,[&](FRHIReadbackResult&& r){++calls;result=std::move(r);}));
    after=device.ReadbackStats(); assert(after.copies==before.copies+1 && after.immediateSubmissions==before.immediateSubmissions && calls==0);
    texture.reset(); device.ClearAndPresent(clear);
    device.WaitIdle(); assert(device.BeginFrame()); assert(calls==1); device.ClearAndPresent(clear);
    device.FlushReadbacks(); assert(calls==1 && result.ok && result.bytes.size()==32);
    assert(std::abs(int(result.bytes[0])-64)<=1 && std::abs(int(result.bytes[1])-128)<=1 && std::abs(int(result.bytes[2])-191)<=1 && result.bytes[3]==255);
    {
        const std::uint8_t pixel[]={12,34,56,255}; FRHITextureDesc d; d.width=d.height=1; d.initialData=pixel;
        auto image=device.CreateTexture(d); assert(image); int count=0;
        assert(device.ReadbackTexture(*image,[&](FRHIReadbackResult&& r){++count;assert(r.ok && r.bytes.size()==4 && r.bytes[0]==12);}));
        image.reset(); device.RequestResize(64,64); assert(device.BeginFrame()); assert(count==1); device.ClearAndPresent(clear); device.PumpReadbacks(); assert(count==1);
    }
    {
        FRHITextureDesc d; d.width=4; d.height=2; d.renderTarget=true;
        auto image=device.CreateTexture(d); assert(image); assert(device.BeginFrame());
        auto c=device.CreateCommandList(); FRHIRenderPassDesc p; p.width=4; p.height=2;
        FRHIColorAttachment a; a.texture=image.get(); a.load=ERHILoadOp::Clear; a.clear={.25f,.5f,.75f,1.f}; p.colors.push_back(a);
        c->BeginRenderPass(p); c->EndRenderPass(); c.reset(); int count=0;
        assert(device.ReadbackTexture(*image,[&](FRHIReadbackResult&& r){++count;assert(r.ok && r.bytes[3]==255);}));
        image.reset(); device.ClearAndPresent(clear);
        assert(device.BeginFrame()); device.ClearAndPresent(clear);
        device.FlushReadbacks(); assert(count==1); device.PumpReadbacks(); assert(count==1);
    }
    std::cout << "Vulkan ReadbackMidFrame and ReadbackIdle: PASS\n";
}
static bool CheckCompute(FVulkanDevice& device, std::string& error) {
    const auto require=[&](bool ok,const char* label) { if (!ok) std::cerr << "Compute probe " << label << ": " << error << '\n'; return ok; };
    RegisterLazyComputeShader("ComputeProbe");
    FGlobalShaderMap map;
    if (!require(map.Init(device,error),"shader map init") ||
        !require(!map.IsComputeCompiled("ComputeProbe"),"lazy shader initially absent")) return false;
    auto* shader=map.FindCompute("ComputeProbe",0,error);
    if (!require(shader!=nullptr,"shader")) return false;
    if (!require(map.IsComputeCompiled("ComputeProbe"),"lazy shader compiled after lookup")) return false;
    if (!require(device.GetOrCreateComputeShader("ComputeProbe",0,error)==shader,"cache")) return false;
    FRHIGraphicsPipelineDesc display; display.shaderName="ComputeProbeDisplay"; display.vertexSource=""; display.fragmentSource="";
    display.colorFormats={ERHIPixelFormat::RGBA32F};
    auto* pipeline=device.GetOrCreatePipeline(display,error);
    if (!require(pipeline!=nullptr,"display pipeline")) return false;
    FShaderParameterLayout layout;
    struct FParameters { FRHITexture* image; } params{};
    if (!require(device.BuildShaderParameterLayout(*pipeline,{{"uInput",offsetof(FParameters,image),EShaderParameterType::Texture}},layout,error),"display layout")) return false;
    float vectors[4]={1.f,2.f,3.f,4.f}; float scalar=.5f;
    auto vectorBuffer=device.CreateBuffer(ERHIBufferUsage::Storage,vectors,sizeof(vectors));
    auto scalarBuffer=device.CreateBuffer(ERHIBufferUsage::Storage,&scalar,sizeof(scalar));
    const std::uint32_t identities[2]={3,0}; FRHITextureDesc identityDesc;
    identityDesc.width=identityDesc.height=1; identityDesc.format=ERHIPixelFormat::RG32UI; identityDesc.initialData=identities;
    identityDesc.minFilter=identityDesc.magFilter=ERHITextureFilter::Linear; // compute path must override integer sampling to nearest
    auto identity=device.CreateTexture(identityDesc);
    FRHITextureDesc imageDesc; imageDesc.width=imageDesc.height=1; imageDesc.format=ERHIPixelFormat::RGBA16F; imageDesc.storage=true;
    auto image=device.CreateTexture(imageDesc);
    FRHITextureDesc targetDesc; targetDesc.width=targetDesc.height=1; targetDesc.format=ERHIPixelFormat::RGBA32F; targetDesc.renderTarget=true;
    auto target=device.CreateTexture(targetDesc);
    if (!require(vectorBuffer && scalarBuffer && identity && image && target,"resources")) return false;
    params.image=image.get();
    const glm::vec3 offsets[2]={{0.f,.5f,0.f},{0.f,0.f,1.f}};
    for (int iteration=0;iteration<2;++iteration) {
        if (!require(device.BeginFrame(),"begin")) return false;
        auto commands=device.CreateCommandList();
        if (iteration) {
            vectors[0]=2.f; vectors[1]=4.f; vectors[2]=6.f; vectors[3]=8.f;
            if (!require(device.UpdateBuffer(*vectorBuffer,vectors,sizeof(vectors)),"reupload")) return false;
        }
        if (!require(commands->SetComputeShader(*shader),"set shader") ||
            !require(commands->SetStorageBuffer("vectorData",*vectorBuffer),"vector buffer") ||
            !require(commands->SetStorageBuffer("scalarData",*scalarBuffer),"scalar buffer") ||
            !require(commands->SetStorageImage("uOutput",*image),"storage image")) return false;
        const int unit=shader->TextureUnit("uIdentity"); if (!require(unit>=0,"integer sampler")) return false;
        commands->SetTexture(static_cast<unsigned>(unit),*identity);
        commands->SetUniformArray(shader->UniformLocation("offsets"),offsets,iteration ? 1u : 2u);
        commands->SetUniform(shader->UniformLocation("scale"),2.f);
        commands->SetUniform(shader->UniformLocation("uDirection"),glm::ivec2(1,2));
        commands->SetUniform(shader->UniformLocation("transform"),glm::mat3(2.f));
        commands->Transition(*image,iteration ? ERHIAccess::ShaderRead : ERHIAccess::Undefined,ERHIAccess::ShaderWrite);
        if (!require(commands->Dispatch(1,1,1),"dispatch")) return false;
        commands->Transition(*image,ERHIAccess::ShaderWrite,ERHIAccess::ShaderRead);
        FRHIRenderPassDesc pass; pass.width=pass.height=1; FRHIColorAttachment color; color.texture=target.get(); color.load=ERHILoadOp::Clear;
        pass.colors.push_back(color); commands->BeginRenderPass(pass); commands->SetPipeline(*pipeline); commands->SetParameters(*pipeline,&params,layout);
        commands->Draw(3); commands->EndRenderPass();
        if (!require(commands->CheckError("compute probe",error),"commands")) return false;
        commands.reset(); device.PresentRendered(); device.WaitIdle();
        std::vector<std::uint8_t> bytes;
        if (!require(ReadAsync(device,*target,bytes,error) && bytes.size()==16,"readback")) return false;
        float result[4]; std::memcpy(result,bytes.data(),sizeof(result));
        const float expected0[4]={7.5f,4.5f,4.f,6.f}, expected1[4]={8.5f,6.5f,6.f,10.f};
        const auto* expected=iteration ? expected1 : expected0;
        for (int i=0;i<4;++i) if (!require(result[i]==expected[i],"pixel mismatch")) { std::cerr << "channel "<<i<<" got "<<result[i]<<" expected "<<expected[i]<<'\n'; return false; }
    }
    std::cout << "Compute storage, integer sampler, fragment readback and reupload: PASS\n"; return true;
}
int main() {
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    assert(FVulkanDevice::ContiguousCompletedPrefix(4,8,{5})==4);
    assert(FVulkanDevice::ContiguousCompletedPrefix(4,8,{6,8})==5);
    assert(FVulkanDevice::ContiguousCompletedPrefix(4,8,{})==8);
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
    if(const char* requested=std::getenv("V7_READBACK_DEVICE"))
        FConsoleManager::Get().RegisterConsoleVariable("r.Vulkan.Device","","Vulkan test device")->Set(requested);
    FVulkanDevice device; std::string error;
    const auto initResult=device.Initialize(window, true, error);
    if (initResult != EVulkanInitResult::Ok) {
        device.Shutdown(); glfwDestroyWindow(window); glfwTerminate(); volkFinalize();
        const bool unavailable = initResult == EVulkanInitResult::Unavailable || initResult == EVulkanInitResult::RequestedDeviceNotFound;
        if (unavailable) { std::cout << "SKIP: " << error << '\n'; return 0; }
        std::cerr << "Vulkan initialization failure: " << error << '\n'; return 1;
    }
    device.RequestResize(64, 64);
    CheckFileDialogFrameBoundary(window, device);
    CheckVulkanBackbuffer(device);
    CheckReadbackOrder(device,false);
    CheckReadbackFrames(device);
    CheckPicking(device,&device,nullptr,false);
    CheckPicking(device,&device,nullptr,true);
    {
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        FImGuiVulkanRenderer ui;
        if (!ui.Init(device,error)) { std::cerr << "ImGui Vulkan init: " << error << '\n'; return 1; }
        const std::uint8_t red[]={255,0,0,255};
        FRHITextureDesc imageDesc; imageDesc.width=1; imageDesc.height=1; imageDesc.format=ERHIPixelFormat::RGBA8; imageDesc.initialData=red;
        auto image=device.CreateTexture(imageDesc); assert(image);
        const auto imageHandle=device.GetUITextureHandle(*image); assert(imageHandle);
        assert(device.GetUITextureHandle(*image)==imageHandle);
        auto& io=ImGui::GetIO(); io.DisplaySize=ImVec2(64,64); io.DeltaTime=1.f/60.f;
        ui.NewFrame(); ImGui::NewFrame();
        ImGui::GetBackgroundDrawList()->AddImage(static_cast<ImTextureID>(imageHandle),ImVec2(4,4),ImVec2(60,60));
        ImGui::Render();
        assert(device.BeginFrame());
        auto commands=device.CreateCommandList();
        FRHIRenderPassDesc pass; pass.width=64; pass.height=64;
        FRHIColorAttachment color; color.texture=device.BackbufferTexture(); color.load=ERHILoadOp::Clear;
        pass.colors.push_back(color); commands->BeginRenderPass(pass); commands->EndRenderPass();
        assert(commands->CheckError("ImGui test clear",error)); commands.reset();
        assert(ui.Render(ImGui::GetDrawData(),device));
        device.PresentRendered(); device.WaitIdle();
        FRHITextureDesc targetDesc; targetDesc.width=64; targetDesc.height=64;
        targetDesc.format=ERHIPixelFormat::BGRA8; targetDesc.renderTarget=true;
        auto target=device.CreateTexture(targetDesc); assert(target);
        assert(device.BeginFrame());
        commands=device.CreateCommandList(); color.texture=target.get();
        pass.colors.clear(); pass.colors.push_back(color);
        commands->BeginRenderPass(pass); commands->EndRenderPass();
        assert(commands->CheckError("ImGui offscreen clear",error)); commands.reset();
        assert(ui.RenderToTarget(ImGui::GetDrawData(),device,*target));
        device.PresentRendered();
        image.reset();
        device.WaitIdle();
        std::vector<std::uint8_t> uiPixels;
        assert(ReadAsync(device,*target,uiPixels,error));
        const auto center=static_cast<std::size_t>((32*64+32)*4);
        assert(uiPixels.size()==64u*64u*4u && uiPixels[center]<8 && uiPixels[center+1]<8 && uiPixels[center+2]>247 && uiPixels[center+3]>247);
        std::cout << "ImGui Vulkan registered texture BGRA8 readback: PASS\n";
        const float uiClear[4]={0.f,0.f,0.f,1.f};
        for (int i=0;i<3;++i) { assert(device.BeginFrame()); ui.NewFrame(); device.ClearAndPresent(uiClear); }
        ui.Shutdown(); ImGui::DestroyContext();
        target.reset();
        for (int i=0;i<3;++i) { assert(device.BeginFrame()); device.ClearAndPresent(uiClear); }
        assert(device.ValidationMessageCount()==0);
        std::cout << "ImGui Vulkan init/font/render/shutdown: PASS\n";
    }
    if (!CheckCompute(device,error)) return 1;
    if (!CheckMaterialShading(device,error)) { std::cerr << "Material shading probe: " << error << '\n'; return 1; }
    if (!CheckEnvironmentIBL(device,error)) { std::cerr << "Environment IBL probe: " << error << '\n'; return 1; }
    for (int i=0;i<3;++i) { const float clear[4]={0,0,0,1}; if (!device.BeginFrame()) return 1; device.ClearAndPresent(clear); }
    UHardwareRasterizer rasterizer;
    if (!rasterizer.Init(device, device.ContextGeneration(), &error)) { std::cerr << "Vulkan raster init: " << error << '\n'; return 1; }
    const std::uint8_t pixels[] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    FRHITextureDesc textureDesc; textureDesc.width = 2; textureDesc.height = 2;
    textureDesc.initialData = pixels; textureDesc.format = ERHIPixelFormat::RGBA8;
    auto uploaded = device.CreateTexture(textureDesc); assert(uploaded);
    std::vector<std::uint8_t> readback; assert(ReadAsync(device,*uploaded,readback,error));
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
        FRHITextureDesc cubeDesc; cubeDesc.width=cubeDesc.height=4; cubeDesc.cube=true;
        cubeDesc.format=ERHIPixelFormat::Depth24; cubeDesc.depthStencil=true;
        auto cube=device.CreateTexture(cubeDesc); assert(cube);
        assert(device.BeginFrame()); auto commands=device.CreateCommandList(); assert(commands);
        const Vertex triangle[]={{{-1,-1,0},{0,0,1},{0,0}},{{3,-1,0},{0,0,1},{0,0}},{{-1,3,0},{0,0,1},{0,0}}};
        const uint32_t indices[]={0,1,2}; FMeshInstanceData instance{}; instance.model=glm::mat4(1);
        auto vb=device.CreateBuffer(ERHIBufferUsage::Vertex,triangle,sizeof(triangle));
        auto ib=device.CreateBuffer(ERHIBufferUsage::Index,indices,sizeof(indices));
        auto instances=device.CreateBuffer(ERHIBufferUsage::Instance,&instance,sizeof(instance));
        assert(vb && ib && instances);
        auto desc=FPointShadowShader::Description(); desc.cullMode=ERHICullMode::Back; desc.frontFace=ERHIFrontFace::CW;
        auto* pipeline=device.GetOrCreatePipeline(desc,error); assert(pipeline);
        FShaderParameterLayout layout; assert(device.BuildShaderParameterLayout(*pipeline,FPointShadowShader::Fields(),layout,error));
        commands->Transition(*cube,ERHIAccess::Undefined,ERHIAccess::DepthWrite);
        for (unsigned face=0;face<6;++face) {
            FRHIRenderPassDesc pass; pass.width=pass.height=4; pass.depth.texture=cube.get();
            pass.depth.cubeFace=face; pass.depth.load=ERHILoadOp::Clear; pass.depth.clearDepth=1.0f;
            commands->BeginRenderPass(pass); commands->SetPipeline(*pipeline); commands->SetCullMode(ERHICullMode::Back);
            commands->SetVertexInput(*vb,desc.vertexLayout,ib.get()); commands->SetInstanceInput(*instances,desc.instanceLayout,0);
            FPointShadowShader::FParameters params{}; params.uShadowMatrix=glm::mat4(1);
            params.uShadowMatrix[1][1]=0.5f; params.uShadowMatrix[3][1]=-0.5f; params.uShadowMatrix[3][2]=0.1f*(face+1);
            commands->SetParameters(*pipeline,&params,layout); commands->DrawIndexedInstanced(3,0,1);
            params.uShadowMatrix[3][1]=0.5f; params.uShadowMatrix[3][2]=0.05f*(face+1);
            commands->SetParameters(*pipeline,&params,layout); commands->DrawIndexedInstanced(3,0,1); commands->EndRenderPass();
        }
        commands->Transition(*cube,ERHIAccess::DepthWrite,ERHIAccess::ShaderRead);
        assert(commands->CheckError("cube",error)); commands.reset(); device.PresentRendered(); device.WaitIdle();
        std::vector<uint8_t> data; assert(ReadAsync(device,*cube,data,error)); assert(data.size()==6*16*sizeof(float));
        for (unsigned face=0;face<6;++face) for (unsigned pixel=0;pixel<16;++pixel) {
            float value=0; std::memcpy(&value,data.data()+(face*16+pixel)*sizeof(float),sizeof(value));
            const float expected=(pixel/4<2 ? 0.1f : 0.05f)*(face+1);
            assert(std::abs(value-expected)<0.00001f);
        }
    }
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
        const std::uint8_t materialPixel[]={64,128,192,255};
        FRHITextureDesc materialDesc; materialDesc.width=materialDesc.height=1; materialDesc.initialData=materialPixel;
        const Vertex triangle[] = {{{-0.8f,-0.8f,0.5f},{0,0,1},{0,0}}, {{0.8f,-0.8f,0.5f},{0,0,1},{1,0}}, {{0,0.8f,0.5f},{0,0,1},{0.5f,1}}};
        const uint32_t indices[] = {0,1,2};
        FMeshInstanceData instance{}; instance.model = glm::mat4(1); instance.normal = glm::mat3(1);
        instance.identities = {37, 5};
        instance.baseColorRoughness = {1.0f, 1.0f, 1.0f, 0.3f};
        instance.metallicMicroOcclusionAOOpacity = {0.75f, 0.4f, 0.67f, 1.0f};
        instance.emissiveTilingX = {0.5f, 1.5f, 2.0f, 1.0f};
        instance.tilingY.x = 1.0f;
        instance.tilingY.z = 0.37f;
        auto verticesBuffer = device.CreateBuffer(ERHIBufferUsage::Vertex, triangle, sizeof(triangle));
        auto indicesBuffer = device.CreateBuffer(ERHIBufferUsage::Index, indices, sizeof(indices));
        auto instanceBuffer = device.CreateBuffer(ERHIBufferUsage::Instance, &instance, sizeof(instance));
        assert(verticesBuffer && indicesBuffer && instanceBuffer);
        auto desc = FBaseShader::Description(); desc.depthCompare = ERHIDepthCompare::Always; desc.depthWrite = true; desc.cullMode = ERHICullMode::None;
        auto* pipeline = device.GetOrCreatePipeline(desc, error); if (!pipeline) { std::cerr << error << '\n'; return 1; }
        FShaderParameterLayout layout; assert(device.BuildShaderParameterLayout(*pipeline, FBaseShader::Fields(), layout, error));
        auto commands = device.CreateCommandList(); assert(commands);
        commands->BeginRenderPass(pass); commands->SetPipeline(*pipeline);
        auto materialTexture=device.CreateTexture(materialDesc); assert(materialTexture);
        commands->SetVertexInput(*verticesBuffer, desc.vertexLayout, indicesBuffer.get());
        commands->SetInstanceInput(*instanceBuffer, desc.instanceLayout, 0);
        FBaseShader::FParameters params{}; params.uViewProjection = glm::mat4(1);
        params.uHasDiffuseTexture=1; params.uDiffuseTexture=materialTexture.get();
        commands->SetParameters(*pipeline, &params, layout); commands->DrawIndexedInstanced(3, 0, 1);
        FMeshInstanceData updated[] = {instance, instance}; updated[0].identities.x = 38;
        assert(device.UpdateBuffer(*instanceBuffer, updated, sizeof(updated)));
        commands->SetPipeline(*pipeline); commands->SetInstanceInput(*instanceBuffer, desc.instanceLayout, 0);
        commands->SetParameters(*pipeline, &params, layout); commands->DrawIndexedInstanced(3, 0, 1);
        commands->EndRenderPass();
        if (!commands->CheckError("raster", error)) { std::cerr << error << '\n'; return 1; }
        commands.reset(); device.PresentRendered(); device.WaitIdle();
        std::vector<uint8_t> identity; assert(ReadAsync(device,*colors[5],identity,error));
        const size_t center = 16 * 32 + 16;
        std::uint32_t ids[2];
        std::memcpy(ids, identity.data() + center * sizeof(ids), sizeof(ids));
        assert(ids[0] == 38 && ids[1] == 5);
        const glm::vec4 expected[] = {{0.0f, 0.0f, 1.0f, 0.67f}, {0.0f, 0.0f, 1.0f, 0.4f},
            {64.0f/255.0f, 128.0f/255.0f, 192.0f/255.0f, 0.3f}, {0.75f, 0.37f, 0.0f, 0.0f}};
        for (unsigned attachment = 1; attachment <= 4; ++attachment) {
            std::vector<std::uint8_t> bytes;
            assert(ReadAsync(device, *colors[attachment], bytes, error));
            float value[4];
            std::memcpy(value, bytes.data() + center * sizeof(value), sizeof(value));
            for (int channel = 0; channel < 4; ++channel)
                assert(std::abs(value[channel] - expected[attachment-1][channel]) < 0.001f);
        }
    }
    {
        FRHIMeshUploadAdapter adapter; UGPUMeshCache cache(adapter); cache.SetDevice(&device);
        auto mesh = std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(0.5f))); assert(mesh);
        auto oldTarget = device.CreateTexture(UHardwareGBuffer::PooledColorDesc(0, 32, 32)); assert(oldTarget);
        assert(device.BeginFrame());
        const auto previousReleases = device.RetiredTextureReleaseCount();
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
    const std::uint8_t shutdownPixel[]={23,45,67,255}; FRHITextureDesc shutdownDesc;
    shutdownDesc.width=shutdownDesc.height=1; shutdownDesc.initialData=shutdownPixel;
    auto shutdownTexture=device.CreateTexture(shutdownDesc); assert(shutdownTexture); int shutdownCalls=0;
    assert(device.ReadbackTexture(*shutdownTexture,[&](FRHIReadbackResult&& r){++shutdownCalls;assert(r.ok && r.bytes[0]==23);assert(device.ReadbackStats().pending==0);}));
    shutdownTexture.reset(); device.Shutdown(); assert(shutdownCalls==1);
    assert(device.Initialize(window,true,error)==EVulkanInitResult::Ok); device.RequestResize(64,64);
    FRHITextureDesc unfinishedDesc; unfinishedDesc.width=unfinishedDesc.height=2; unfinishedDesc.renderTarget=true;
    auto unfinished=device.CreateTexture(unfinishedDesc), undefined=device.CreateTexture(unfinishedDesc); assert(unfinished && undefined);
    assert(device.BeginFrame()); auto unfinishedCommands=device.CreateCommandList(); FRHIRenderPassDesc unfinishedPass; unfinishedPass.width=unfinishedPass.height=2;
    FRHIColorAttachment unfinishedColor; unfinishedColor.texture=unfinished.get(); unfinishedColor.load=ERHILoadOp::Clear; unfinishedPass.colors.push_back(unfinishedColor);
    unfinishedCommands->BeginRenderPass(unfinishedPass); unfinishedCommands->EndRenderPass(); unfinishedCommands.reset();
    int unfinishedCalls=0, failedCalls=0;
    assert(device.ReadbackTexture(*unfinished,[&](FRHIReadbackResult&& r){++unfinishedCalls;assert(!r.ok && r.error.find("not submitted")!=std::string::npos && device.ReadbackStats().pending==0);}));
    assert(!device.ReadbackTexture(*undefined,[&](FRHIReadbackResult&& r){++failedCalls;assert(!r.ok && r.error.find("initialized texture")!=std::string::npos && device.ReadbackStats().pending==0);}));
    unfinished.reset(); undefined.reset(); device.Shutdown(); assert(unfinishedCalls==1 && failedCalls==1);
    assert(device.ValidationMessageCount() == 0);
    glfwDestroyWindow(window);
    glfwDefaultWindowHints(); glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* glWindow=glfwCreateWindow(16,16,"GL readback order",nullptr,nullptr); assert(glWindow);
    glfwMakeContextCurrent(glWindow); glewExperimental=GL_TRUE; assert(glewInit()==GLEW_OK); glGetError();
    SetActiveRenderTargetContextGeneration(1);
    { FOpenGLDevice gl(1); CheckReadbackOrder(gl,true); CheckGLBackbuffer(gl); CheckPicking(gl,nullptr,glWindow,false); CheckPicking(gl,nullptr,glWindow,true); }
    SetActiveRenderTargetContextGeneration(0); glfwDestroyWindow(glWindow);
    glfwTerminate(); volkFinalize();
    std::cout << "Vulkan RHI interface and active-frame upload retirement: PASS\n";
}
