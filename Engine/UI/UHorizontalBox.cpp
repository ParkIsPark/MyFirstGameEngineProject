#include "UHorizontalBox.h"
#include <algorithm>
glm::vec2 UHorizontalBox::DesiredSize() const { glm::vec2 size(0); int n=0; for(const auto& c:children_) if(c->visibility!=EVisibility::Collapsed) { auto d=c->DesiredSize(); size.y=(std::max)(size.y,d.y); size.x+=d.x; ++n; } size.x+=padding*(std::max)(0,n-1); return size; }
void UHorizontalBox::ArrangeChildren() { float x=geometry_.pos.x; for(auto& c:children_) { if(c->visibility==EVisibility::Collapsed) continue; auto d=c->DesiredSize(); c->geometry_={{x,geometry_.pos.y},{d.x,geometry_.size.y}}; c->ArrangeChildren(); x+=d.x+padding; } }
