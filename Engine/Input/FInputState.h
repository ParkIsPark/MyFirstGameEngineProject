#pragma once
#include "../Core/EngineAPI.h"
#include <array>
#include <vector>
#include <glm/glm.hpp>

struct GLFWwindow;
struct FInputEdge { bool mouse=false; int code=0; bool pressed=false; int mods=0; glm::vec2 cursor{}; bool character=false; bool pointerAllowed=true; bool keyboardAllowed=true; };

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
    const std::vector<FInputEdge>& Edges() const { return edges_; }
    void ApplyRoutedInput(const FInputState& original, const std::vector<FInputEdge>& kept, const bool consumed[8], const bool consumedKeys[349], bool keyboardAllowed, bool pointerAllowed);
    void SetCharacters(const std::vector<unsigned>& chars) { chars_ = chars; }
    static void InstallUICallbacks(GLFWwindow* window);
    static void RemoveUICallbacks(GLFWwindow* window);
    void ClearKey(int k) { if(k>=0 && k<349) { keys_[k]=pressed_[k]=released_[k]=false; RemoveEdges(false,k); } }
    void ClearMouseDelta() { mouseDelta_ = glm::vec2(0); }
    void ClearMouseButton(int b) { if(b>=0 && b<8) { buttons_[b]=mousePressed_[b]=mouseReleased_[b]=false; RemoveEdges(true,b); } }
    static FInputState Capture(GLFWwindow* window, const FInputState& prev);
    void ClearKeyboard() { keys_.fill(false); pressed_.fill(false); released_.fill(false); chars_.clear(); RemoveEdges(false,-1); }
    void ClearMouse() { buttons_.fill(false); mousePressed_.fill(false); mouseReleased_.fill(false); RemoveEdges(true,-1); scroll_ = glm::vec2(0.0f); mouseDelta_ = glm::vec2(0.0f); }

private:
    friend struct FInputStateTestAccess;
    void RemoveEdges(bool mouse, int code);
    void ApplyEdges();
    std::array<bool, 349> keys_{};
    std::array<bool, 349> pressed_{};
    std::array<bool, 8> buttons_{}, mousePressed_{}, mouseReleased_{};
    std::array<bool, 349> released_{};
    glm::vec2 scroll_{}; std::vector<unsigned> chars_;
    std::vector<FInputEdge> edges_;
    glm::vec2 mouseDelta_{0.0f};
    double mouseX_ = 0.0, mouseY_ = 0.0;
    bool hasMouse_ = false;
};
