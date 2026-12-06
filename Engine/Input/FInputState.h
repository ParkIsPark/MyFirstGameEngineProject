#pragma once
#include <array>
#include <glm/glm.hpp>

struct GLFWwindow;

struct FInputState
{
    bool Key(int glfwKey) const;
    bool KeyPressed(int glfwKey) const;
    glm::vec2 MouseDelta() const { return mouseDelta_; }
    bool MouseButton(int button) const;
    static FInputState Capture(GLFWwindow* window, const FInputState& prev);
    void ClearKeyboard() { keys_.fill(false); pressed_.fill(false); }
    void ClearMouse() { buttons_.fill(false); mouseDelta_ = glm::vec2(0.0f); }

private:
    std::array<bool, 349> keys_{};
    std::array<bool, 349> pressed_{};
    std::array<bool, 8> buttons_{};
    glm::vec2 mouseDelta_{0.0f};
    double mouseX_ = 0.0, mouseY_ = 0.0;
    bool hasMouse_ = false;
};
