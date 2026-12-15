#include "UCheckBox.h"
bool UCheckBox::OnMouseDown(const FPointerEvent& e) { if(e.button!=0) return false; pressed_=true; return true; }
bool UCheckBox::OnMouseUp(const FPointerEvent& e) { if(e.button!=0 || !pressed_) return false; pressed_=false; const auto g=Geometry(); if(e.insideClip && e.pos.x>=g.pos.x && e.pos.y>=g.pos.y && e.pos.x<g.pos.x+g.size.x && e.pos.y<g.pos.y+g.size.y) { isChecked=!isChecked; if(OnCheckStateChanged) OnCheckStateChanged(isChecked); } return true; }
void UCheckBox::Paint(FWidgetDrawList& l) const { FWidgetDrawElement e; e.pos=geometry_.pos; e.size=geometry_.size; e.color=isChecked ? glm::vec4(.2f,.8f,.5f,1) : glm::vec4(.2f,.2f,.2f,1); l.elements.push_back(e); }
