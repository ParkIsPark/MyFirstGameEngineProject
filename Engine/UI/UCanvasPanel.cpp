#include "UCanvasPanel.h"
#include <algorithm>
bool UCanvasPanel::AddChild(std::shared_ptr<UWidget> child) { return AddChild(std::move(child), {}); }
bool UCanvasPanel::AddChild(std::shared_ptr<UWidget> child, const FCanvasSlot& slot) {
    if (!UPanelWidget::AddChild(std::move(child))) return false; slots_.push_back(slot); return true;
}
void UCanvasPanel::RemoveChild(UWidget* child) {
    for (size_t i=0;i<children_.size();++i) if (children_[i].get()==child) { slots_.erase(slots_.begin()+i); break; }
    UPanelWidget::RemoveChild(child);
}
FCanvasSlot* UCanvasPanel::Slot(UWidget* child) { for (size_t i=0;i<children_.size();++i) if(children_[i].get()==child) return &slots_[i]; return nullptr; }
std::vector<UWidget*> UCanvasPanel::OrderedChildren() const {
    std::vector<size_t> order(children_.size()); for(size_t i=0;i<order.size();++i) order[i]=i;
    std::stable_sort(order.begin(),order.end(),[this](size_t a,size_t b){return slots_[a].zOrder<slots_[b].zOrder;});
    std::vector<UWidget*> result; for(auto i:order) result.push_back(children_[i].get()); return result;
}
void UCanvasPanel::ArrangeChildren() {
    for(size_t i=0;i<children_.size();++i) {
        auto& c=children_[i]; const auto& s=slots_[i];
        const glm::vec2 span=geometry_.size*(s.anchors.max-s.anchors.min);
        glm::vec2 size;
        size.x = s.anchors.min.x == s.anchors.max.x ? s.offsets.z : span.x - s.offsets.x - s.offsets.z;
        size.y = s.anchors.min.y == s.anchors.max.y ? s.offsets.w : span.y - s.offsets.y - s.offsets.w;
        size = glm::max(size, glm::vec2(0));
        c->geometry_={geometry_.pos+geometry_.size*s.anchors.min+glm::vec2(s.offsets.x,s.offsets.y)-size*s.alignment,size};
        c->ArrangeChildren();
    }
}
