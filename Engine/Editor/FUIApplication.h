#pragma once
#include "../Framework/FEngineLoop.h"
#include <memory>

struct GLFWwindow;
class FVulkanDevice;
class FImGuiVulkanRenderer;

class FUIApplication final : public IUIFrame
{
public:
    void Init(GLFWwindow* window, FVulkanDevice* device = nullptr);
    void Shutdown();
    void BeginFrame() override;
    void EndFrame() override;
private:
    FVulkanDevice* vulkanDevice_ = nullptr;
    std::shared_ptr<FImGuiVulkanRenderer> vulkanRenderer_;
};
