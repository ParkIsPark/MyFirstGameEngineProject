#include "FWidgetApplication.h"
#include "UPanelWidget.h"
#include "UCanvasPanel.h"
#define GLFW_DLL
#include <GLFW/glfw3.h>
#include <algorithm>
#include <unordered_set>

namespace {
using Path = std::vector<std::shared_ptr<UWidget>>;
struct Node { std::shared_ptr<UWidget> widget; std::vector<Node> children; };

Node Snapshot(const std::shared_ptr<UWidget>& widget) {
    Node node{widget, {}};
    auto* panel = dynamic_cast<UPanelWidget*>(widget.get());
    if (!panel) return node;
    auto children = panel->Children();
    if (auto* canvas = dynamic_cast<UCanvasPanel*>(widget.get())) {
        const auto order = canvas->OrderedChildren();
        for (auto* item : order) {
            auto it = std::find_if(children.begin(), children.end(), [item](const auto& child) { return child.get() == item; });
            if (it != children.end()) node.children.push_back(Snapshot(*it));
        }
    } else {
        for (const auto& child : children) node.children.push_back(Snapshot(child));
    }
    return node;
}
bool Visible(const UWidget* w) { return w->visibility == EVisibility::Visible || w->visibility == EVisibility::HitTestInvisible; }
bool ContainsNode(const UWidget* widget, const UWidget* target) {
    if (!Visible(widget)) return false;
    if (widget == target) return true;
    if (auto* panel = dynamic_cast<const UPanelWidget*>(widget))
        for (const auto& child : panel->Children()) if (ContainsNode(child.get(), target)) return true;
    return false;
}
bool InRect(const UWidget* w, glm::vec2 pos) {
    const auto g = w->Geometry();
    return pos.x >= g.pos.x && pos.y >= g.pos.y && pos.x < g.pos.x + g.size.x && pos.y < g.pos.y + g.size.y;
}
void CollectHits(const Node& node, glm::vec2 pos, Path& prefix, std::vector<Path>& hits) {
    UWidget* w = node.widget.get();
    if (w->visibility != EVisibility::Visible || !InRect(w, pos)) return;
    prefix.push_back(node.widget);
    const auto before = hits.size();
    for (auto it = node.children.rbegin(); it != node.children.rend(); ++it) CollectHits(*it, pos, prefix, hits);
    if (hits.size() == before && w->IsHitTestable()) hits.push_back(prefix);
    prefix.pop_back();
}
bool FindPath(const Node& node, UWidget* target, Path& path) {
    if (!Visible(node.widget.get())) return false;
    path.push_back(node.widget);
    if (node.widget.get() == target) return true;
    for (const auto& child : node.children) if (FindPath(child, target, path)) return true;
    path.pop_back(); return false;
}
void Flatten(const Node& node, std::vector<std::shared_ptr<UWidget>>& out) {
    if (!Visible(node.widget.get())) return;
    out.push_back(node.widget);
    for (const auto& child : node.children) Flatten(child, out);
}
bool Has(const Path& path, const UWidget* widget) {
    return std::any_of(path.begin(), path.end(), [widget](const auto& item) { return item.get() == widget; });
}
}

void FWidgetApplication::SetViewportRect(glm::vec2 origin, glm::vec2 size) { origin_=origin; size_=size; Layout(); }
void FWidgetApplication::AddToViewport(std::shared_ptr<UWidget> root, int z) {
    if (!root || root->Parent() || Contains(root.get()) ||
        std::any_of(roots_.begin(), roots_.end(), [&](const Root& r) { return r.widget == root; })) return;
    roots_.push_back({std::move(root),z});
    std::stable_sort(roots_.begin(), roots_.end(), [](const Root& a, const Root& b) { return a.z < b.z; });
    Layout();
}
void FWidgetApplication::RemoveFromViewport(UWidget* root) {
    auto it = std::find_if(roots_.begin(), roots_.end(), [root](const Root& r) { return r.widget.get() == root; });
    if (it == roots_.end()) return;
    if (auto focused = focused_.lock()) {
        for (UWidget* p=focused.get(); p; p=p->Parent()) if (p==root) { focused_.reset(); break; }
    }
    hover_.erase(std::remove_if(hover_.begin(), hover_.end(), [root](const auto& w) {
        for (UWidget* p = w.get(); p; p = p->Parent()) if (p == root) return true;
        return false;
    }), hover_.end());
    // Captured paths keep their targets alive until release. Detached targets are skipped.
    roots_.erase(it);
}
bool FWidgetApplication::Contains(UWidget* w) const {
    if (!w) return false;
    for (const auto& root : roots_) if (ContainsNode(root.widget.get(), w)) return true;
    return false;
}
UWidget* FWidgetApplication::FocusedWidget() const {
    const auto focused=focused_.lock();
    return focused && Contains(focused.get()) ? focused.get() : nullptr;
}
void FWidgetApplication::SetFocus(UWidget* w) {
    focused_.reset();
    if (!w || !Contains(w) || !w->IsFocusable()) return;
    for (const auto& root : roots_) {
        Path path;
        if (FindPath(Snapshot(root.widget), w, path)) { focused_=path.back(); return; }
    }
}
bool FWidgetApplication::HasVisibleWidgets() const { for (const auto& r : roots_) if (Visible(r.widget.get())) return true; return false; }
bool FWidgetApplication::NeedsInputRouting() const { return !roots_.empty() || hasConsumedKeys_ || consumed_[0] || consumed_[1] || consumed_[2]; }
void FWidgetApplication::Layout() {
    const auto roots = roots_;
    for (const auto& r : roots) { r.widget->geometry_={{0,0},size_}; r.widget->ArrangeChildren(); }
}
void FWidgetApplication::Tick() {
    if (roots_.empty()) { drawList_.reset(); hasTime_ = false; return; }
    const double now=clock_ ? clock_() : glfwGetTime();
    const float dt=hasTime_ ? static_cast<float>((std::max)(0.0,(std::min)(0.1,now-lastTime_))) : 0.f;
    hasTime_=true; lastTime_=now;
    std::vector<std::shared_ptr<UWidget>> widgets;
    const auto roots = roots_;
    for (const auto& r : roots) Flatten(Snapshot(r.widget), widgets);
    for (const auto& widget : widgets) if (Contains(widget.get())) widget->Tick(dt);
    Layout();
    if (roots_.empty()) { drawList_.reset(); return; }
    auto list = std::make_shared<FWidgetDrawList>(); list->viewportSize=size_;
    widgets.clear(); const auto paintRoots = roots_;
    for (const auto& r : paintRoots) Flatten(Snapshot(r.widget), widgets);
    for (const auto& widget : widgets) if (Contains(widget.get())) widget->Paint(*list);
    drawList_=std::move(list);
}
FInputSnapshot FWidgetApplication::RouteInput(const FInputSnapshot& raw) {
    if (!NeedsInputRouting()) return raw;
    Layout(); FInputSnapshot out=raw; const glm::vec2 pos=raw.cursor-origin_;
    std::vector<Node> trees; const auto roots = roots_;
    for (const auto& root : roots) trees.push_back(Snapshot(root.widget));
    std::vector<Path> hits; Path prefix;
    for (auto it=trees.rbegin(); it!=trees.rend(); ++it) CollectHits(*it,pos,prefix,hits);
    const Path hit = hits.empty() ? Path{} : hits.front();
    const Path previousHover = hover_;
    for (auto it=previousHover.rbegin(); it!=previousHover.rend(); ++it)
        if (Contains(it->get()) && !Has(hit,it->get())) (*it)->OnMouseLeave();
    for (const auto& w : hit) if (Contains(w.get()) && !Has(previousHover,w.get())) w->OnMouseEnter();
    hover_.clear(); for (const auto& w : hit) if (Contains(w.get())) hover_.push_back(w);
    auto bubble = [&](const Path& path, const auto& fn, std::unordered_set<UWidget*>* visited = nullptr) {
        for (auto it=path.rbegin(); it!=path.rend(); ++it) {
            UWidget* widget=it->get();
            if (Contains(widget) && (!visited || visited->insert(widget).second) && fn(widget)) return true;
        }
        return false;
    };
    std::unordered_set<UWidget*> moved;
    for (const auto& path : hits) if (bubble(path,[&](UWidget* w){return w->OnMouseMove({pos,-1});}, &moved)) { out.world.ClearMouseDelta(); break; }
    for (int b=0; b<3; ++b) {
        if (raw.pressed[b]) {
            captured_[b].clear(); consumed_[b]=false; Path selected;
            std::unordered_set<UWidget*> visited;
            for (const auto& path : hits) {
                if (selected.empty()) selected=path;
                if (bubble(path,[&](UWidget* w){return w->OnMouseDown({pos,b});}, &visited)) { selected=path; consumed_[b]=true; break; }
            }
            captured_[b]=selected;
            if (!consumed_[b] && !selected.empty() && !Contains(selected.back().get())) captured_[b].clear();
            UWidget* focus=nullptr;
            for (auto it=selected.rbegin();it!=selected.rend();++it) if (Contains(it->get()) && (*it)->IsFocusable()) { focus=it->get(); break; }
            SetFocus(focus);
        }
        if (raw.released[b]) {
            std::unordered_set<UWidget*> visited;
            bool handled = !captured_[b].empty() && bubble(captured_[b],[&](UWidget* w){return w->OnMouseUp({pos,b});}, &visited);
            if (!handled && !consumed_[b]) {
                for (const auto& path : hits) {
                    if (path != captured_[b] && bubble(path,[&](UWidget* w){return w->OnMouseUp({pos,b});}, &visited)) { handled=true; break; }
                }
            }
            consumed_[b] = consumed_[b] || handled;
        }
        if (consumed_[b]) { out.down[b]=out.pressed[b]=out.released[b]=false; out.world.ClearMouseButton(b); }
        if (raw.released[b] || !raw.down[b]) { captured_[b].clear(); consumed_[b]=false; }
    }
    Path keyPath;
    UWidget* focus = FocusedWidget();
    for (const auto& tree : trees) if (FindPath(tree, focus, keyPath)) break;
    auto eraseHandled=[&](std::vector<FKeyEvent>& events,bool down) {
        events.erase(std::remove_if(events.begin(),events.end(),[&](const FKeyEvent& e) {
            bool handled=!raw.keyboardBlocked && bubble(keyPath,[&](UWidget* w){return down ? w->OnKeyDown(e) : w->OnKeyUp(e);});
            if (e.key>=0 && e.key<349) {
                if (down) consumedKeys_[e.key]=handled;
                else { handled=handled || consumedKeys_[e.key]; consumedKeys_[e.key]=false; }
                if (handled) out.world.ClearKey(e.key);
            }
            return handled || raw.keyboardBlocked;
        }),events.end());
    };
    eraseHandled(out.keyDowns,true); eraseHandled(out.keyUps,false);
    hasConsumedKeys_=false;
    for (int k=0;k<349;++k) if (consumedKeys_[k]) { out.world.ClearKey(k); hasConsumedKeys_=true; }
    out.chars.erase(std::remove_if(out.chars.begin(),out.chars.end(),[&](unsigned c){return bubble(keyPath,[&](UWidget* w){return w->OnChar(c);});}),out.chars.end());
    out.world.SetCharacters(out.chars);
    return out;
}
