#pragma once
#include "UWidget.h"
#include "EngineAPI.h"
#include <functional>
class ENGINE_API UScrollBar : public UWidget {
public:
    float value=0.f, thumbSize=.2f; std::function<void(float)> OnValueChanged;
    bool IsFocusable() const override { return true; }
    void OnMouseCaptureLost() override { dragging_=false; }
    bool OnMouseDown(const FPointerEvent&) override;
    bool OnMouseUp(const FPointerEvent&) override;
    bool OnMouseMove(const FPointerEvent&) override;
    void Paint(FWidgetDrawList&) const override;
private: bool dragging_=false; void Update(float);
};
