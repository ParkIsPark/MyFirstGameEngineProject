#pragma once
#include "UWidget.h"
#include "EngineAPI.h"
#include <functional>
class ENGINE_API UCheckBox : public UWidget {
public:
    bool isChecked=false; std::function<void(bool)> OnCheckStateChanged;
    bool IsFocusable() const override { return true; }
    void OnMouseCaptureLost() override { pressed_=false; }
    bool OnMouseDown(const FPointerEvent&) override;
    bool OnMouseUp(const FPointerEvent&) override;
    void Paint(FWidgetDrawList&) const override;
private: bool pressed_=false;
};
