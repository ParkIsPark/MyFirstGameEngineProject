#include "UPanelWidget.h"
#include "UUserWidget.h"
#include <algorithm>
UPanelWidget::~UPanelWidget() { if (!children_.empty()) InvalidateWidgetTree(); for (auto& c : children_) { c->parent_ = nullptr; ++c->attachmentVersion_; } }
bool UPanelWidget::AddChild(std::shared_ptr<UWidget> c) {
    if (!c || c->parent_ || c.get() == this) return false;
    for (UWidget* p = this; p; p = p->Parent()) if (p == c.get()) return false;
    if (auto* user=dynamic_cast<UUserWidget*>(c.get())) user->EnsureConstructed();
    c->parent_ = this; children_.push_back(std::move(c)); InvalidateWidgetTree(); return true;
}
void UPanelWidget::RemoveChild(UWidget* child) {
    auto it = std::find_if(children_.begin(), children_.end(), [child](const auto& c) { return c.get() == child; });
    if (it != children_.end()) { (*it)->parent_ = nullptr; ++(*it)->attachmentVersion_; children_.erase(it); InvalidateWidgetTree(); }
}
void UPanelWidget::ArrangeChildren() { for (auto& c : children_) { c->geometry_ = geometry_; c->ArrangeChildren(); } }
