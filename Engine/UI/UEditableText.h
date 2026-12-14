#pragma once
#include "UWidget.h"
#include "UTextBlock.h"
#include "EngineAPI.h"
#include <functional>
#include <string>
class ENGINE_API UEditableText : public UWidget {
public:
    std::string text; std::function<void(std::string)> OnTextCommitted;
    std::shared_ptr<FWidgetFontAtlas> font;
    void Paint(FWidgetDrawList&) const override;
    bool IsFocusable() const override { return true; }
    bool OnMouseDown(const FPointerEvent& e) override { return e.button==0; }
    bool OnKeyDown(const FKeyEvent&) override;
    bool OnChar(unsigned) override;
private: mutable UTextBlock display_;
};
