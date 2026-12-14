#include "UVerticalBox.h"
#include <algorithm>
glm::vec2 UVerticalBox::DesiredSize() const { glm::vec2 size(0); int n=0; for(const auto& c:children_) if(c->visibility!=EVisibility::Collapsed) { auto d=c->DesiredSize(); size.x=(std::max)(size.x,d.x); size.y+=d.y; ++n; } size.y+=padding*(std::max)(0,n-1); return size; }
void UVerticalBox::ArrangeChildren() { float y=geometry_.pos.y; for(auto& c:children_) { if(c->visibility==EVisibility::Collapsed) continue; auto d=c->DesiredSize(); c->geometry_={{geometry_.pos.x,y},{geometry_.size.x,d.y}}; c->ArrangeChildren(); y+=d.y+padding; } }
