#pragma once
#include "EngineAPI.h"
#include "EngineAPI.h"
#include "FWidgetInput.h"
#include "FWidgetDrawList.h"
#include <memory>
#include <cstdint>
#include <vector>
struct FWidgetGeometry { glm::vec2 pos{}, size{}; };
enum class EVisibility { Visible, Hidden, Collapsed, HitTestInvisible };
class UWidget;
ENGINE_API void InvalidateWidgetMembership(UWidget* widget);
// Preserve property-style visibility assignment while recording capture cancellation.
class FWidgetVisibility {
public:
    FWidgetVisibility() = default;
    FWidgetVisibility(const FWidgetVisibility& other) : value_(other.value_), hiddenVersion_(other.hiddenVersion_) {}
    operator EVisibility() const { return value_; }
    FWidgetVisibility& operator=(EVisibility value) {
        if (value != value_ && (value == EVisibility::Hidden || value == EVisibility::Collapsed)) ++hiddenVersion_;
        const bool wasVisible=value_==EVisibility::Visible || value_==EVisibility::HitTestInvisible;
        const bool nowVisible=value==EVisibility::Visible || value==EVisibility::HitTestInvisible;
        value_=value; if(wasVisible!=nowVisible && owner_) InvalidateWidgetMembership(owner_); return *this;
    }
    FWidgetVisibility& operator=(const FWidgetVisibility& other) { return *this = other.value_; }
    std::uint64_t HiddenVersion() const { return hiddenVersion_; }
private:
    friend class UWidget;
    UWidget* owner_=nullptr;
    EVisibility value_=EVisibility::Visible;
    std::uint64_t hiddenVersion_=0;
};
class UPanelWidget;
class FWidgetApplication;
class ENGINE_API UWidget {
public:
    UWidget();
    UWidget(const UWidget& other);
    UWidget& operator=(const UWidget& other);
    virtual ~UWidget() = default;
    virtual void Tick(float) {}
    virtual void Paint(FWidgetDrawList&) const {}
    virtual glm::vec2 DesiredSize() const { return {0,0}; }
    virtual bool OnMouseDown(const FPointerEvent&) { return false; }
    virtual bool OnMouseUp(const FPointerEvent&) { return false; }
    virtual bool OnMouseMove(const FPointerEvent&) { return false; }
    virtual void OnMouseCaptureLost() {}
    virtual void OnMouseEnter() {} virtual void OnMouseLeave() {}
    virtual void OnFocusChanged(bool) {}
    virtual bool OnKeyDown(const FKeyEvent&) { return false; }
    virtual bool OnKeyUp(const FKeyEvent&) { return false; }
    virtual bool OnChar(unsigned) { return false; }
    virtual bool IsFocusable() const { return false; }
    virtual bool IsHitTestable() const { return true; }
    const FWidgetGeometry& Geometry() const { return geometry_; }
    FWidgetVisibility visibility;
    UWidget* Parent() const { return parent_; }
    std::uint64_t AttachmentVersion() const { return attachmentVersion_; }
    std::uint64_t MembershipVersion() const { return membershipVersion_; }
    void AdvanceMembershipVersion();
protected:
    friend class UButton; friend class UPanelWidget; friend class FWidgetApplication; friend class UCanvasPanel; friend class UVerticalBox; friend class UHorizontalBox; friend class UUserWidget;
    virtual void ArrangeChildren() {}
    FWidgetGeometry geometry_{}; UWidget* parent_ = nullptr; std::uint64_t attachmentVersion_ = 0, membershipVersion_ = 0;
};
