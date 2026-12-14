#include "UProgressBar.h"
#include <algorithm>
void UProgressBar::Paint(FWidgetDrawList& l) const {
    FWidgetDrawElement e; e.pos=geometry_.pos; e.size=geometry_.size; e.color=background;
    if(radial) { e.kind=FWidgetDrawElement::Ring; e.ringInner=(std::min)(geometry_.size.x,geometry_.size.y)*0.35f; e.ringFill=1.f; }
    l.elements.push_back(e); e.color=color;
    const float p=std::clamp(percent,0.f,1.f);
    if(radial) e.ringFill=p; else e.size.x*=p;
    l.elements.push_back(e);
}
