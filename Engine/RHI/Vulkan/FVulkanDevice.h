#pragma once
#include <cstdint>
#include <memory>
#include <string>
struct GLFWwindow;

class FVulkanDevice {
public:
    FVulkanDevice();
    ~FVulkanDevice();
    bool Initialize(GLFWwindow* window, bool enableValidation, std::string& error);
    void Shutdown();
    bool BeginFrame();
    void ClearAndPresent(const float rgba[4]);
    void RequestResize(int width, int height);
    void WaitIdle();
    bool CaptureLastPresented(const std::string& pngPath, std::string& error);
    std::uint32_t ValidationMessageCount() const;
    std::uint32_t MinimizedFrameCount() const;
private:
    struct FState;
    std::unique_ptr<FState> state_;
};
