#pragma once
#include "UContentWidget.h"
#include "EngineAPI.h"
#include <functional>
class ENGINE_API UButton : public UContentWidget {
public:
    glm::vec4 color{0.2f,0.3f,0.4f,1.f};
    std::function<void()> OnClicked;
    bool IsHitTestable() const override { return true; }
    bool IsFocusable() const override { return true; }
    void OnMouseCaptureLost() override { pressed_=false; }
    bool OnMouseDown(const FPointerEvent&) override;
    bool OnMouseUp(const FPointerEvent&) override;
    void Paint(FWidgetDrawList&) const override;
protected: void ArrangeChildren() override;
private: bool pressed_ = false;
};
