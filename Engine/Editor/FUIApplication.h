#pragma once
#include "../Framework/FEngineLoop.h"

struct GLFWwindow;

class FUIApplication final : public IUIFrame
{
public:
    void Init(GLFWwindow* window);
    void Shutdown();
    void BeginFrame() override;
    void EndFrame() override;
};
