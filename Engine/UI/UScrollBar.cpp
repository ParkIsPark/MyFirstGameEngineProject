#include "UScrollBar.h"
#include <algorithm>
void UScrollBar::Update(float y) { const float thumb=std::clamp(thumbSize,0.f,1.f); const float travel=geometry_.size.y*(1-thumb); const float v=travel>0 ? std::clamp((y-geometry_.pos.y-geometry_.size.y*thumb*.5f)/travel,0.f,1.f) : 0.f; if(v!=value) { value=v; if(OnValueChanged) OnValueChanged(v); } }
bool UScrollBar::OnMouseDown(const FPointerEvent& e) { if(e.button!=0) return false; dragging_=true; Update(e.pos.y); return true; }
bool UScrollBar::OnMouseUp(const FPointerEvent& e) { if(e.button!=0 || !dragging_) return false; Update(e.pos.y); dragging_=false; return true; }
bool UScrollBar::OnMouseMove(const FPointerEvent& e) { if(!dragging_) return false; Update(e.pos.y); return true; }
void UScrollBar::Paint(FWidgetDrawList& l) const { FWidgetDrawElement e; e.pos=geometry_.pos; e.size=geometry_.size; e.color={.2f,.2f,.2f,1}; l.elements.push_back(e); const float t=std::clamp(thumbSize,0.f,1.f); e.pos.y+=(1-t)*e.size.y*std::clamp(value,0.f,1.f); e.size.y*=t; e.color={.6f,.6f,.6f,1}; l.elements.push_back(e); }
