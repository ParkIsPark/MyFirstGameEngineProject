#include "UUserWidget.h"
UUserWidget::~UUserWidget() { SetRoot(nullptr); }
bool UUserWidget::SetRoot(std::shared_ptr<UWidget> root) {
    if(root && (root->parent_ || root.get()==this)) return false;
    for(UWidget* p=this; p; p=p->Parent()) if(p==root.get()) return false;
    if (auto* user=dynamic_cast<UUserWidget*>(root.get())) user->EnsureConstructed();
    if(root_) { root_->parent_=nullptr; ++root_->attachmentVersion_; InvalidateWidgetMembership(root_.get()); }
    root_=std::move(root); if(root_) { root_->parent_=this; InvalidateWidgetMembership(root_.get()); } return true;
}
void UUserWidget::ArrangeChildren() { if(root_) { root_->geometry_=geometry_; root_->ArrangeChildren(); } }
