#include "UWidget.h"
#include "UPanelWidget.h"
#include "UUserWidget.h"
#include <atomic>
namespace { std::atomic<std::uint64_t> nextMembership{1}; }
UWidget::UWidget() : membershipVersion_(nextMembership.fetch_add(1)) { visibility.owner_=this; }
UWidget::UWidget(const UWidget& other) : visibility(other.visibility), geometry_(other.geometry_), membershipVersion_(nextMembership.fetch_add(1)) { visibility.owner_=this; }
UWidget& UWidget::operator=(const UWidget& other) {
    if(this!=&other) { visibility=other.visibility; geometry_=other.geometry_; InvalidateWidgetMembership(this); }
    return *this;
}
void UWidget::AdvanceMembershipVersion() { membershipVersion_=nextMembership.fetch_add(1); }
void InvalidateWidgetMembership(UWidget* widget) {
    if(!widget) return;
    widget->AdvanceMembershipVersion();
    if(auto* panel=dynamic_cast<UPanelWidget*>(widget)) for(const auto& child:panel->Children()) InvalidateWidgetMembership(child.get());
    if(auto* user=dynamic_cast<UUserWidget*>(widget)) if(user->Root()) InvalidateWidgetMembership(user->Root().get());
}
