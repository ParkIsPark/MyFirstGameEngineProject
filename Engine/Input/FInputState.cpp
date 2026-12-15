#include "FInputState.h"
#define GLFW_DLL
#include <GLFW/glfw3.h>
#include <unordered_map>
#include <algorithm>
namespace {
struct Callbacks { GLFWscrollfun scroll=nullptr; GLFWcharfun character=nullptr; GLFWkeyfun key=nullptr; GLFWmousebuttonfun button=nullptr; glm::vec2 amount{}; std::vector<unsigned> chars; std::vector<FInputEdge> edges; };
std::unordered_map<GLFWwindow*, Callbacks> callbacks;
void ScrollCallback(GLFWwindow* w,double x,double y) { auto& c=callbacks[w]; c.amount+=glm::vec2((float)x,(float)y); if(c.scroll) c.scroll(w,x,y); }
void CharCallback(GLFWwindow* w,unsigned ch) { auto& c=callbacks[w]; c.chars.push_back(ch); double x=0,y=0; glfwGetCursorPos(w,&x,&y); c.edges.push_back({false,static_cast<int>(ch),false,0,{float(x),float(y)},true}); if(c.character) c.character(w,ch); }
void KeyCallback(GLFWwindow* w,int key,int scancode,int action,int mods) { auto& c=callbacks[w]; if(action==GLFW_PRESS || action==GLFW_RELEASE) { double x=0,y=0; glfwGetCursorPos(w,&x,&y); c.edges.push_back({false,key,action==GLFW_PRESS,mods,{float(x),float(y)}}); } if(c.key) c.key(w,key,scancode,action,mods); }
void MouseCallback(GLFWwindow* w,int button,int action,int mods) { auto& c=callbacks[w]; if(action==GLFW_PRESS || action==GLFW_RELEASE) { double x=0,y=0; glfwGetCursorPos(w,&x,&y); c.edges.push_back({true,button,action==GLFW_PRESS,mods,{float(x),float(y)}}); } if(c.button) c.button(w,button,action,mods); }
}
void FInputState::InstallUICallbacks(GLFWwindow* w) {
    if (!w || callbacks.find(w)!=callbacks.end()) return;
    auto& c=callbacks[w]; c.scroll=glfwSetScrollCallback(w,ScrollCallback); c.character=glfwSetCharCallback(w,CharCallback); c.key=glfwSetKeyCallback(w,KeyCallback); c.button=glfwSetMouseButtonCallback(w,MouseCallback);
}
void FInputState::RemoveUICallbacks(GLFWwindow* w) {
    auto it=callbacks.find(w); if(it==callbacks.end()) return;
    glfwSetScrollCallback(w,it->second.scroll); glfwSetCharCallback(w,it->second.character); glfwSetKeyCallback(w,it->second.key); glfwSetMouseButtonCallback(w,it->second.button); callbacks.erase(it);
}

void FInputState::RemoveEdges(bool mouse,int code) { edges_.erase(std::remove_if(edges_.begin(),edges_.end(),[&](const FInputEdge& e){ return e.mouse==mouse && (code<0 || (!e.character && e.code==code)); }),edges_.end()); }
void FInputState::ApplyEdges() { for(const auto& e:edges_) { if(e.character) continue; if(e.mouse && e.code>=0 && e.code<8) (e.pressed?mousePressed_:mouseReleased_)[e.code]=true; else if(!e.mouse && e.code>=0 && e.code<349) (e.pressed?pressed_:released_)[e.code]=true; } }
void FInputState::ApplyRoutedInput(const FInputState& original,const std::vector<FInputEdge>& kept,const bool consumed[8],const bool consumedKeys[349],bool keyboardAllowed,bool pointerAllowed) {
    for(int k=0;k<349;++k) { keys_[k]=original.keys_[k] && keyboardAllowed && !consumedKeys[k]; pressed_[k]=released_[k]=false; }
    for(int b=0;b<8;++b) { buttons_[b]=original.buttons_[b] && pointerAllowed && !consumed[b]; mousePressed_[b]=mouseReleased_[b]=false; }
    edges_=kept; ApplyEdges();
    if(!pointerAllowed) { mouseDelta_={}; scroll_={}; }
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
    if(it!=callbacks.end()) { state.scroll_=it->second.amount; state.chars_=std::move(it->second.chars); state.edges_=std::move(it->second.edges); it->second.amount={}; it->second.chars.clear(); it->second.edges.clear(); }
    if (!glfwGetWindowAttrib(window, GLFW_FOCUSED)) {
        for (int key=0;key<=GLFW_KEY_LAST;++key) state.released_[key]=prev.keys_[key];
        for (int b=0;b<=GLFW_MOUSE_BUTTON_LAST;++b) state.mouseReleased_[b]=prev.buttons_[b];
        state.mouseX_=-1.0e9; state.mouseY_=-1.0e9;
        state.scroll_={}; state.chars_.clear(); state.edges_.clear(); return state;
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
    state.ApplyEdges();
    return state;
}
