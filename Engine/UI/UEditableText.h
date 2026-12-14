#pragma once
#include "UWidget.h"
#include "UTextBlock.h"
#include "EngineAPI.h"
#include <functional>
#include <string>
class ENGINE_API UEditableText : public UWidget {
public:
    std::string text, hintText; std::function<void(std::string)> OnTextCommitted;
    std::shared_ptr<FWidgetFontAtlas> font;
    void Paint(FWidgetDrawList&) const override;
    bool IsFocusable() const override { return true; }
    bool OnMouseDown(const FPointerEvent& e) override { return e.button==0; }
    void OnFocusChanged(bool focused) override { focused_=focused; if (focused) caret_=text.size(); }
    bool OnKeyDown(const FKeyEvent&) override;
    bool OnChar(unsigned) override;
    bool OnKeyUp(const FKeyEvent& e) override { return e.key!=258; }
private: mutable UTextBlock display_; size_t caret_=0; bool focused_=false;
};
