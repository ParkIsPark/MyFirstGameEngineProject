#include "FInputState.h"
#define GLFW_DLL
#include <GLFW/glfw3.h>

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
    if (!glfwGetWindowAttrib(window, GLFW_FOCUSED)) return state;
    for (int key = GLFW_KEY_SPACE; key <= GLFW_KEY_LAST; ++key)
    {
        state.keys_[key] = glfwGetKey(window, key) == GLFW_PRESS;
        state.pressed_[key] = state.keys_[key] && !prev.keys_[key];
    }
    for (int button = 0; button <= GLFW_MOUSE_BUTTON_LAST; ++button)
        state.buttons_[button] = glfwGetMouseButton(window, button) == GLFW_PRESS;
    glfwGetCursorPos(window, &state.mouseX_, &state.mouseY_);
    if (prev.hasMouse_)
        state.mouseDelta_ = glm::vec2(static_cast<float>(state.mouseX_ - prev.mouseX_),
                                      static_cast<float>(state.mouseY_ - prev.mouseY_));
    state.hasMouse_ = true;
    return state;
}
