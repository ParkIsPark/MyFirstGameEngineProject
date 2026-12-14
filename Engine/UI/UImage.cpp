#include "UImage.h"
void UImage::Paint(FWidgetDrawList& l) const { const auto id=cache_.Acquire(path); if(!id || !cache_.Bind(l,id)) return; FWidgetDrawElement e; e.kind=FWidgetDrawElement::Image; e.pos=geometry_.pos; e.size=geometry_.size; e.color=color; e.texture=id; e.uv={0,0,1,1}; l.elements.push_back(e); }
