#pragma once
#include "../Core/EngineAPI.h"
#include <array>
#include <vector>
#include <glm/glm.hpp>

struct GLFWwindow;

struct ENGINE_API FInputState
{
    bool Key(int glfwKey) const;
    bool KeyPressed(int glfwKey) const;
    glm::vec2 MouseDelta() const { return mouseDelta_; }
    bool MouseButton(int button) const;
    glm::vec2 Cursor() const { return {static_cast<float>(mouseX_), static_cast<float>(mouseY_)}; }
    bool HasMousePosition() const { return hasMouse_; }
    bool MousePressed(int b) const { return b>=0 && b<8 && mousePressed_[b]; }
    bool MouseReleased(int b) const { return b>=0 && b<8 && mouseReleased_[b]; }
    bool KeyReleased(int k) const { return k>=0 && k<349 && released_[k]; }
    glm::vec2 Scroll() const { return scroll_; }
    const std::vector<unsigned>& Characters() const { return chars_; }
    void SetCharacters(const std::vector<unsigned>& chars) { chars_ = chars; }
    static void InstallUICallbacks(GLFWwindow* window);
    static void RemoveUICallbacks(GLFWwindow* window);
    void ClearKey(int k) { if(k>=0 && k<349) keys_[k]=pressed_[k]=released_[k]=false; }
    void ClearMouseDelta() { mouseDelta_ = glm::vec2(0); }
    void ClearMouseButton(int b) { if(b>=0 && b<8) buttons_[b]=mousePressed_[b]=mouseReleased_[b]=false; }
    static FInputState Capture(GLFWwindow* window, const FInputState& prev);
    void ClearKeyboard() { keys_.fill(false); pressed_.fill(false); released_.fill(false); chars_.clear(); }
    void ClearMouse() { buttons_.fill(false); mousePressed_.fill(false); mouseReleased_.fill(false); scroll_ = glm::vec2(0.0f); mouseDelta_ = glm::vec2(0.0f); }

private:
    friend struct FInputStateTestAccess;
    std::array<bool, 349> keys_{};
    std::array<bool, 349> pressed_{};
    std::array<bool, 8> buttons_{}, mousePressed_{}, mouseReleased_{};
    std::array<bool, 349> released_{};
    glm::vec2 scroll_{}; std::vector<unsigned> chars_;
    glm::vec2 mouseDelta_{0.0f};
    double mouseX_ = 0.0, mouseY_ = 0.0;
    bool hasMouse_ = false;
};
