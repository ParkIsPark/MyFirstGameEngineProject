#include "UBorder.h"
void UBorder::Paint(FWidgetDrawList& l) const { FWidgetDrawElement e; e.pos=geometry_.pos; e.size=geometry_.size; e.color=color; e.borderWidth=borderWidth; l.elements.push_back(e); }
