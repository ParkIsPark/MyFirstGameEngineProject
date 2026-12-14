#pragma once
#include "FWidgetInput.h"
#include "FWidgetDrawList.h"
#include <memory>
#include <vector>
struct FWidgetGeometry { glm::vec2 pos{}, size{}; };
enum class EVisibility { Visible, Hidden, Collapsed, HitTestInvisible };
class UPanelWidget;
class FWidgetApplication;
class UWidget {
public:
    virtual ~UWidget() = default;
    virtual void Tick(float) {}
    virtual void Paint(FWidgetDrawList&) const {}
    virtual glm::vec2 DesiredSize() const { return {0,0}; }
    virtual bool OnMouseDown(const FPointerEvent&) { return false; }
    virtual bool OnMouseUp(const FPointerEvent&) { return false; }
    virtual bool OnMouseMove(const FPointerEvent&) { return false; }
    virtual void OnMouseEnter() {} virtual void OnMouseLeave() {}
    virtual bool OnKeyDown(const FKeyEvent&) { return false; }
    virtual bool OnKeyUp(const FKeyEvent&) { return false; }
    virtual bool OnChar(unsigned) { return false; }
    virtual bool IsFocusable() const { return false; }
    virtual bool IsHitTestable() const { return true; }
    const FWidgetGeometry& Geometry() const { return geometry_; }
    EVisibility visibility = EVisibility::Visible;
    UWidget* Parent() const { return parent_; }
protected:
    friend class UPanelWidget; friend class FWidgetApplication; friend class UCanvasPanel;
    virtual void ArrangeChildren() {}
    FWidgetGeometry geometry_{}; UWidget* parent_ = nullptr;
};
