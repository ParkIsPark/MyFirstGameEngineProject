#include "UPanelWidget.h"
#include "UUserWidget.h"
#include <algorithm>
UPanelWidget::~UPanelWidget() { for (auto& c : children_) { c->parent_ = nullptr; ++c->attachmentVersion_; InvalidateWidgetMembership(c.get()); } }
bool UPanelWidget::AddChild(std::shared_ptr<UWidget> c) {
    if (!c || c->parent_ || c.get() == this) return false;
    for (UWidget* p = this; p; p = p->Parent()) if (p == c.get()) return false;
    if (auto* user=dynamic_cast<UUserWidget*>(c.get())) user->EnsureConstructed();
    c->parent_ = this; InvalidateWidgetMembership(c.get()); children_.push_back(std::move(c)); return true;
}
void UPanelWidget::RemoveChild(UWidget* child) {
    auto it = std::find_if(children_.begin(), children_.end(), [child](const auto& c) { return c.get() == child; });
    if (it != children_.end()) { (*it)->parent_ = nullptr; ++(*it)->attachmentVersion_; InvalidateWidgetMembership(it->get()); children_.erase(it); }
}
void UPanelWidget::ArrangeChildren() { for (auto& c : children_) { c->geometry_ = geometry_; c->ArrangeChildren(); } }
