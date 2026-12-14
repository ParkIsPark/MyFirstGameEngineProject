#include "FInputState.h"
#define GLFW_DLL
#include <GLFW/glfw3.h>
#include <unordered_map>
namespace {
struct Callbacks { GLFWscrollfun scroll=nullptr; GLFWcharfun character=nullptr; glm::vec2 amount{}; std::vector<unsigned> chars; };
std::unordered_map<GLFWwindow*, Callbacks> callbacks;
void ScrollCallback(GLFWwindow* w,double x,double y) { auto& c=callbacks[w]; c.amount+=glm::vec2((float)x,(float)y); if(c.scroll) c.scroll(w,x,y); }
void CharCallback(GLFWwindow* w,unsigned ch) { auto& c=callbacks[w]; c.chars.push_back(ch); if(c.character) c.character(w,ch); }
}
void FInputState::InstallUICallbacks(GLFWwindow* w) {
    if (!w || callbacks.find(w)!=callbacks.end()) return;
    auto& c=callbacks[w]; c.scroll=glfwSetScrollCallback(w,ScrollCallback); c.character=glfwSetCharCallback(w,CharCallback);
}
void FInputState::RemoveUICallbacks(GLFWwindow* w) {
    auto it=callbacks.find(w); if(it==callbacks.end()) return;
    glfwSetScrollCallback(w,it->second.scroll); glfwSetCharCallback(w,it->second.character); callbacks.erase(it);
}

bool FInputState::Key(int key) const
{
    return key >= 0 && key <= GLFW_KEY_LAST && keys_[key];
}
bool FInputState::KeyPressed(int key) const
{
    return key >= 0 && key <= GLFW_KEY_LAST && pressed_[key];
}
bool FInputState::MouseButton(int button) const
{
    return button >= 0 && button <= GLFW_MOUSE_BUTTON_LAST && buttons_[button];
}
FInputState FInputState::Capture(GLFWwindow* window, const FInputState& prev)
{
    FInputState state;
    auto it=callbacks.find(window);
    if(it!=callbacks.end()) { state.scroll_=it->second.amount; state.chars_=std::move(it->second.chars); it->second.amount={}; it->second.chars.clear(); }
    if (!glfwGetWindowAttrib(window, GLFW_FOCUSED)) {
        for (int key=0;key<=GLFW_KEY_LAST;++key) state.released_[key]=prev.keys_[key];
        for (int b=0;b<=GLFW_MOUSE_BUTTON_LAST;++b) state.mouseReleased_[b]=prev.buttons_[b];
        state.mouseX_=-1.0e9; state.mouseY_=-1.0e9;
        state.scroll_={}; state.chars_.clear(); return state;
    }
    for (int key = GLFW_KEY_SPACE; key <= GLFW_KEY_LAST; ++key)
    {
        state.keys_[key] = glfwGetKey(window, key) == GLFW_PRESS;
        state.pressed_[key] = state.keys_[key] && !prev.keys_[key];
        state.released_[key] = !state.keys_[key] && prev.keys_[key];
    }
    for (int button = 0; button <= GLFW_MOUSE_BUTTON_LAST; ++button) {
        state.buttons_[button] = glfwGetMouseButton(window, button) == GLFW_PRESS;
        state.mousePressed_[button] = state.buttons_[button] && !prev.buttons_[button];
        state.mouseReleased_[button] = !state.buttons_[button] && prev.buttons_[button];
    }
    glfwGetCursorPos(window, &state.mouseX_, &state.mouseY_);
    if (prev.hasMouse_)
        state.mouseDelta_ = glm::vec2(static_cast<float>(state.mouseX_ - prev.mouseX_),
                                      static_cast<float>(state.mouseY_ - prev.mouseY_));
    state.hasMouse_ = true;
    return state;
}
