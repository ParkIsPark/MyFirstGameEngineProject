#include "USlider.h"
#include <algorithm>
void USlider::Update(float x) { const float v=geometry_.size.x>0 ? std::clamp((x-geometry_.pos.x)/geometry_.size.x,0.f,1.f) : 0.f; if(v!=value) { value=v; if(OnValueChanged) OnValueChanged(v); } }
bool USlider::OnMouseDown(const FPointerEvent& e) { if(e.button!=0) return false; dragging_=true; Update(e.pos.x); return true; }
bool USlider::OnMouseUp(const FPointerEvent& e) { if(e.button!=0 || !dragging_) return false; Update(e.pos.x); dragging_=false; return true; }
bool USlider::OnMouseMove(const FPointerEvent& e) { if(!dragging_) return false; Update(e.pos.x); return true; }
void USlider::Paint(FWidgetDrawList& l) const { FWidgetDrawElement e; e.pos=geometry_.pos; e.size=geometry_.size; e.color={0.2f,0.2f,0.2f,1}; l.elements.push_back(e); e.size.x*=std::clamp(value,0.f,1.f); e.color={0.2f,0.7f,0.8f,1}; l.elements.push_back(e); }
