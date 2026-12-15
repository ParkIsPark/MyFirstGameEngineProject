#include "UButton.h"
bool UButton::OnMouseDown(const FPointerEvent& e) { if(e.button!=0) return false; pressed_=true; return true; }
bool UButton::OnMouseUp(const FPointerEvent& e) {
    if(e.button!=0 || !pressed_) return false;
    pressed_=false; const auto g=Geometry();
    if(e.insideClip && e.pos.x>=g.pos.x && e.pos.y>=g.pos.y && e.pos.x<g.pos.x+g.size.x && e.pos.y<g.pos.y+g.size.y && OnClicked) OnClicked();
    return true;
}
void UButton::Paint(FWidgetDrawList& l) const { FWidgetDrawElement e; e.pos=geometry_.pos; e.size=geometry_.size; e.color=color; e.radii=glm::vec4(4); l.elements.push_back(e); }

void UButton::ArrangeChildren() { for (auto& c : children_) { const auto d=c->DesiredSize(); c->geometry_=(d.x>0 && d.y>0) ? FWidgetGeometry{geometry_.pos+(geometry_.size-d)*.5f,d} : geometry_; c->ArrangeChildren(); } }
