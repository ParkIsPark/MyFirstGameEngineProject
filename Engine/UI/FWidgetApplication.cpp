#include "FWidgetApplication.h"
#include "UPanelWidget.h"
#include "UCanvasPanel.h"
#include "UUserWidget.h"
#include "UEditableText.h"
#define GLFW_DLL
#include <GLFW/glfw3.h>
#include <algorithm>
#include <unordered_map>

namespace {
using Path = std::vector<std::shared_ptr<UWidget>>;
struct Node { std::shared_ptr<UWidget> widget; std::vector<Node> children; };

Node Snapshot(const std::shared_ptr<UWidget>& widget) {
    Node node{widget, {}};
    auto* panel = dynamic_cast<UPanelWidget*>(widget.get());
    if (!panel) { if (auto* user=dynamic_cast<UUserWidget*>(widget.get())) if (user->Root()) node.children.push_back(Snapshot(user->Root())); return node; }
    auto children = panel->Children();
    if (auto* canvas = dynamic_cast<UCanvasPanel*>(widget.get())) {
        const auto order = canvas->OrderedChildren();
        std::unordered_map<UWidget*, std::shared_ptr<UWidget>> indexed;
        for (const auto& child : children) indexed.emplace(child.get(), child);
        for (auto* item : order) {
            auto it = indexed.find(item);
            if (it != indexed.end()) node.children.push_back(Snapshot(it->second));
        }
    } else {
        for (const auto& child : children) node.children.push_back(Snapshot(child));
    }
    return node;
}
bool Visible(const UWidget* w) { return w->visibility == EVisibility::Visible || w->visibility == EVisibility::HitTestInvisible; }
bool InRect(const UWidget* w, glm::vec2 pos) {
    const auto g = w->Geometry();
    return pos.x >= g.pos.x && pos.y >= g.pos.y && pos.x < g.pos.x + g.size.x && pos.y < g.pos.y + g.size.y;
}
bool CollectHit(const Node& node, glm::vec2 pos, Path& path) {
    UWidget* w = node.widget.get();
    if (w->visibility != EVisibility::Visible || !InRect(w, pos)) return false;
    path.push_back(node.widget);
    for (auto it=node.children.rbegin(); it!=node.children.rend(); ++it)
        if (CollectHit(*it,pos,path)) return true;
    if (w->IsHitTestable()) return true;
    path.pop_back(); return false;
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
}

void FWidgetApplication::SetViewportRect(glm::vec2 origin, glm::vec2 size) { origin_=origin; size_=size; Layout(); }
void FWidgetApplication::AddToViewport(std::shared_ptr<UWidget> root, int z) {
    if (!root || root->Parent() || Contains(root.get()) ||
        std::any_of(roots_.begin(), roots_.end(), [&](const Root& r) { return r.widget == root; })) return;
    if (auto* user=dynamic_cast<UUserWidget*>(root.get())) user->EnsureConstructed();
    roots_.push_back({std::move(root),z,++rootSerial_});
    rootWidgets_.insert(roots_.back().widget.get());
    membership_.clear();
    std::stable_sort(roots_.begin(), roots_.end(), [](const Root& a, const Root& b) { return a.z < b.z; });
    Layout();
}
void FWidgetApplication::RemoveFromViewport(UWidget* root) {
    auto it = std::find_if(roots_.begin(), roots_.end(), [root](const Root& r) { return r.widget.get() == root; });
    if (it == roots_.end()) return;
    auto removed = it->widget;
    const auto tree=Snapshot(removed);
    std::unordered_set<UWidget*> members; std::vector<const Node*> pending{&tree};
    while(!pending.empty()) { const auto* node=pending.back(); pending.pop_back(); if(removalVisits_) ++*removalVisits_; members.insert(node->widget.get()); for(const auto& child:node->children) pending.push_back(&child); }
    roots_.erase(it);
    rootWidgets_.erase(root);
    membership_.clear();
    if (auto focused = focused_.lock()) if(members.count(focused.get())) SetFocus(nullptr);
    hover_.erase(std::remove_if(hover_.begin(), hover_.end(), [&](const auto& weak) {
        if(removalVisits_) ++*removalVisits_;
        auto w=weak.lock();
        return !w || members.count(w.get())!=0;
    }), hover_.end());
    for (int b=0; b<3; ++b) if(auto captured=captured_[b].lock()) if(members.count(captured.get())) ClearCapture(b);
}
void FWidgetApplication::ClearViewport() {
    while (!roots_.empty()) RemoveFromViewport(roots_.back().widget.get());
    SetFocus(nullptr); hover_.clear();
    for (int b=0; b<3; ++b) ClearCapture(b);
    std::fill(std::begin(consumed_),std::end(consumed_),false);
    std::fill(std::begin(consumedKeys_), std::end(consumedKeys_), false);
    hasConsumedKeys_=false; drawList_.reset();
}
bool FWidgetApplication::Contains(UWidget* w) const {
    if (!w) return false;
    if (containsVisits_) ++*containsVisits_;
    const auto cached=membership_.find(w);
    if(cached!=membership_.end() && cached->second.version==w->MembershipVersion()) return cached->second.visible;
    const bool visible=Visible(w) && (rootWidgets_.count(w)!=0 || Contains(w->Parent()));
    membership_[w]={w->MembershipVersion(),visible}; return visible;
}
UWidget* FWidgetApplication::FocusedWidget() const {
    const auto focused=focused_.lock();
    return focused && Contains(focused.get()) ? focused.get() : nullptr;
}
void FWidgetApplication::SetFocus(UWidget* w) {
    auto previous=focused_.lock();
    std::shared_ptr<UWidget> next;
    if (w && Contains(w) && w->IsFocusable()) {
        for (const auto& root : roots_) {
            Path path;
            if (FindPath(Snapshot(root.widget), w, path)) { next=path.back(); break; }
        }
    }
    if (previous==next) { if (!previous) focused_.reset(); return; }
    focused_=next;
    const auto version=++focusVersion_;
    if (previous) previous->OnFocusChanged(false);
    if (version==focusVersion_ && next && Contains(next.get())) next->OnFocusChanged(true);
}
bool FWidgetApplication::HasVisibleWidgets() const { for (const auto& r : roots_) if (Visible(r.widget.get())) return true; return false; }
void FWidgetApplication::ClearCapture(int button) {
    auto widget=captured_[button].lock();
    captured_[button].reset(); capturedVisibility_[button].clear();
    if (widget) widget->OnMouseCaptureLost();
}
void FWidgetApplication::PruneCaptures() {
    for (int b=0; b<3; ++b) {
        auto widget=captured_[b].lock();
        bool invalid=!widget || widget->AttachmentVersion()!=capturedVersion_[b] || !Contains(widget.get());
        std::unordered_map<UWidget*,std::uint64_t> observed;
        for (const auto& item : capturedVisibility_[b]) if (auto ancestor=item.widget.lock()) observed.emplace(ancestor.get(),item.hiddenVersion);
        for (UWidget* p=widget.get(); p; p=p->Parent()) { if(containsVisits_) ++*containsVisits_; auto i=observed.find(p); if(i!=observed.end() && p->visibility.HiddenVersion()!=i->second) invalid=true; }
        if (invalid) ClearCapture(b);
    }
}
bool FWidgetApplication::NeedsInputRouting() {
    PruneCaptures();
    const bool needed=!roots_.empty() || hasConsumedKeys_ || std::any_of(std::begin(consumed_),std::end(consumed_),[](bool v){return v;});
    if (!needed) { hover_.clear(); for (int b=0;b<3;++b) ClearCapture(b); }
    return needed;
}
void FWidgetApplication::Layout() {
    const auto roots = roots_;
    for (const auto& r : roots) { r.widget->geometry_={{0,0},size_}; r.widget->ArrangeChildren(); }
}
void FWidgetApplication::Tick() {
    PruneCaptures();
    if (!FocusedWidget()) SetFocus(nullptr);
    hover_.erase(std::remove_if(hover_.begin(), hover_.end(), [&](const auto& w) { auto p=w.lock(); return !p || !Contains(p.get()); }), hover_.end());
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
    const auto paintRoots = roots_;
    std::function<void(const Node&)> paint = [&](const Node& node) {
        auto* widget=node.widget.get();
        if (!Visible(widget) || !Contains(widget)) return;
        const auto g=widget->Geometry();
        list->PushClip({g.pos.x,g.pos.y,g.pos.x+g.size.x,g.pos.y+g.size.y});
        const auto start=list->elements.size(); widget->Paint(*list); list->ApplyClip(start);
        for(const auto& child:node.children) paint(child);
        list->PopClip();
    };
    for (const auto& r : paintRoots) paint(Snapshot(r.widget));
    drawList_=std::move(list);
}
FInputSnapshot FWidgetApplication::RouteInput(const FInputSnapshot& raw) {
    NeedsInputRouting();
    if (!raw.edges.empty()) {
        // Replay transitions in poll order so a press and release in one poll
        // reach the widget that was under the pointer for each transition.
        FInputSnapshot out=raw; out.edges.clear(); out.keyDowns.clear(); out.keyUps.clear();
        auto events=raw.edges;
        auto hasKey=[&](int code,bool pressed) { return std::any_of(events.begin(),events.end(),[&](const FInputEdge& e){ return !e.mouse && !e.character && e.code==code && e.pressed==pressed; }); };
        for(const auto& e:raw.keyDowns) if(!hasKey(e.key,true)) events.push_back({false,e.key,true,e.mods,raw.cursor});
        for(const auto& e:raw.keyUps) if(!hasKey(e.key,false)) events.push_back({false,e.key,false,e.mods,raw.cursor});
        auto hasButton=[&](int code,bool pressed) { return std::any_of(events.begin(),events.end(),[&](const FInputEdge& e){ return e.mouse && e.code==code && e.pressed==pressed; }); };
        for(int b=0;b<3;++b) { if(raw.pressed[b] && !hasButton(b,true)) events.push_back({true,b,true,0,raw.cursor}); if(raw.released[b] && !hasButton(b,false)) events.push_back({true,b,false,0,raw.cursor}); }
        bool held[3]={raw.down[0],raw.down[1],raw.down[2]};
        for(auto it=events.rbegin();it!=events.rend();++it) if(it->mouse && it->code>=0 && it->code<3) held[it->code]=!it->pressed;
        out.chars.clear();
        for(const auto& edge:events) {
            if(edge.mouse && (edge.code<0 || edge.code>=8)) { continue; }
            if(edge.mouse && edge.code>=3) {
                if(edge.pressed) { consumed_[edge.code]=!edge.pointerAllowed; if(!consumed_[edge.code]) out.edges.push_back(edge); }
                else { if(!consumed_[edge.code] && edge.pointerAllowed) out.edges.push_back(edge); consumed_[edge.code]=false; }
                continue;
            }
            if(edge.mouse && !edge.pointerAllowed && edge.pressed) { ClearCapture(edge.code); consumed_[edge.code]=true; held[edge.code]=true; out.pressed[edge.code]=false; continue; }
            FInputSnapshot step=raw; step.edges.clear(); step.keyDowns.clear(); step.keyUps.clear(); step.chars.clear(); step.world=out.world;
            step.keyboardBlocked=raw.keyboardBlocked || !edge.keyboardAllowed;
            for(int b=0;b<3;++b) { step.down[b]=held[b]; step.pressed[b]=step.released[b]=false; }
            step.pointerCancelled=!edge.pointerAllowed;
            if(edge.pointerAllowed) step.cursor=edge.cursor;
            if(edge.mouse) { held[edge.code]=edge.pressed; step.down[edge.code]=edge.pressed; (edge.pressed?step.pressed:step.released)[edge.code]=true; }
            else if(edge.character) { if(!step.keyboardBlocked) step.chars.push_back(static_cast<unsigned>(edge.code)); }
            else (edge.pressed?step.keyDowns:step.keyUps).push_back({edge.code,edge.mods});
            auto routed=RouteInput(step); out.world=std::move(routed.world);
            const bool kept=edge.mouse ? (edge.pressed?routed.pressed[edge.code]:routed.released[edge.code]) : edge.character ? !routed.chars.empty() : !(edge.pressed?routed.keyDowns:routed.keyUps).empty();
            if(kept) { out.edges.push_back(edge); if(edge.character) out.chars.push_back(static_cast<unsigned>(edge.code)); else if(!edge.mouse) (edge.pressed?out.keyDowns:out.keyUps).push_back({edge.code,edge.mods}); }
            else if(edge.mouse) { if(edge.pressed) out.pressed[edge.code]=false; else out.released[edge.code]=false; }
        }
        FInputSnapshot tail=raw; tail.edges.clear(); tail.keyDowns.clear(); tail.keyUps.clear(); tail.world=out.world;
        tail.keyboardBlocked=raw.finalKeyboardBlocked;
        tail.chars.clear();
        for(unsigned c:raw.chars) if(std::none_of(events.begin(),events.end(),[&](const FInputEdge& e){ return e.character && static_cast<unsigned>(e.code)==c; })) tail.chars.push_back(c);
        for(int b=0;b<3;++b) { tail.pressed[b]=false; tail.released[b]=false; }
        auto routed=RouteInput(tail); out.world=std::move(routed.world); out.chars.insert(out.chars.end(),routed.chars.begin(),routed.chars.end());
        out.world.SetCharacters(out.chars);
        const bool textFocused=dynamic_cast<UEditableText*>(FocusedWidget())!=nullptr;
        out.world.ApplyRoutedInput(raw.world,out.edges,consumed_,consumedKeys_,!raw.finalKeyboardBlocked && !textFocused,raw.finalPointerAllowed);
        for(int b=0;b<3;++b) { out.down[b]=out.world.MouseButton(b); out.pressed[b]=out.world.MousePressed(b); out.released[b]=out.world.MouseReleased(b); }
        return out;
    }
    UWidget* const focusedAtFrameStart=FocusedWidget();
    const bool textFocusedAtFrameStart=dynamic_cast<UEditableText*>(focusedAtFrameStart)!=nullptr;
    if (!roots_.empty()) Layout();
    FInputSnapshot out=raw; const glm::vec2 pos=raw.cursor-origin_;
    if (raw.pointerCancelled) out.world.ClearMouse();
    if (raw.keyboardBlocked) out.world.ClearKeyboard();
    std::vector<Node> trees; const auto roots = roots_;
    for (const auto& root : roots) trees.push_back(Snapshot(root.widget));
    Path hit;
    for (auto it=trees.rbegin(); it!=trees.rend(); ++it) if (CollectHit(*it,pos,hit)) break;
    Path previousHover;
    for (const auto& weak : hover_) if (auto widget=weak.lock()) previousHover.push_back(std::move(widget));
    std::unordered_set<UWidget*> hitSet, previousSet;
    hitSet.reserve(hit.size()); previousSet.reserve(previousHover.size());
    for (const auto& widget : hit) { if (hoverVisits_) ++*hoverVisits_; hitSet.insert(widget.get()); }
    for (const auto& widget : previousHover) { if (hoverVisits_) ++*hoverVisits_; previousSet.insert(widget.get()); }
    for (auto it=previousHover.rbegin(); it!=previousHover.rend(); ++it)
        { if (hoverVisits_) ++*hoverVisits_; if (Contains(it->get()) && !hitSet.count(it->get())) (*it)->OnMouseLeave(); }
    for (const auto& w : hit) { if (hoverVisits_) ++*hoverVisits_; if (Contains(w.get()) && !previousSet.count(w.get())) w->OnMouseEnter(); }
    hover_.clear(); for (const auto& w : hit) if (Contains(w.get())) hover_.push_back(w);
    auto bubble = [&](const Path& path, const auto& fn) {
        for (auto it=path.rbegin(); it!=path.rend(); ++it) {
            UWidget* widget=it->get();
            if (Contains(widget) && fn(widget)) return true;
        }
        return false;
    };
    Path movePath = hit;
    for (int b=0; b<3; ++b) if (raw.down[b]) {
        if (auto captured=captured_[b].lock()) {
            movePath.clear();
            for (const auto& root : roots_) if (FindPath(Snapshot(root.widget), captured.get(), movePath)) break;
            break;
        }
    }
    if (!raw.pointerCancelled && bubble(movePath,[&](UWidget* w){return w->OnMouseMove({pos,-1});})) out.world.ClearMouseDelta();
    for (int b=0; b<3; ++b) {
        if (raw.pressed[b]) {
            ClearCapture(b); consumed_[b]=false;
            UWidget* const hitRoot=hit.empty()?nullptr:hit.front().get(); std::uint64_t rootVersion=0;
            for(const auto& root:roots_) if(root.widget.get()==hitRoot) { rootVersion=root.serial; break; }
            std::shared_ptr<UWidget> target;
            std::uint64_t attachment=0;
            std::vector<CaptureVisibility> visibilityPath, candidatePath;
            std::vector<std::uint64_t> candidateVersions;
            for (const auto& widget : hit) { candidatePath.push_back({widget,widget->visibility.HiddenVersion()}); candidateVersions.push_back(widget->AttachmentVersion()); }
            for (size_t i=hit.size(); i>0; --i) {
                const auto& widget=hit[i-1]; if (!Contains(widget.get())) continue;
                if (widget->OnMouseDown({pos,b})) {
                    consumed_[b]=true; target=widget; attachment=candidateVersions[i-1];
                    visibilityPath.assign(candidatePath.begin(),candidatePath.begin()+i); break;
                }
            }
            if (!target && !hit.empty()) {
                target=hit.back(); attachment=candidateVersions.back(); visibilityPath=std::move(candidatePath);
            }
            bool visibleThroughout=true;
            for (const auto& item : visibilityPath) {
                auto widget=item.widget.lock();
                if (widget && widget->visibility.HiddenVersion()!=item.hiddenVersion) visibleThroughout=false;
            }
            const bool rootStillPresent=std::any_of(roots_.begin(),roots_.end(),[&](const Root& root){return root.widget.get()==hitRoot && root.serial==rootVersion;});
            if (target && visibleThroughout && attachment==target->AttachmentVersion() && rootStillPresent && Contains(target.get())) {
                captured_[b]=target; capturedVersion_[b]=attachment; capturedVisibility_[b]=std::move(visibilityPath);
            } else if (target && consumed_[b]) target->OnMouseCaptureLost();
            UWidget* focus=nullptr;
            for (auto it=hit.rbegin();it!=hit.rend();++it) if (Contains(it->get()) && (*it)->IsFocusable()) { focus=it->get(); break; }
            SetFocus(focus);
        }
        if (raw.pointerCancelled) ClearCapture(b);
        if (raw.released[b] && !raw.pointerCancelled) {
            PruneCaptures();
            Path releasePath;
            if (auto captured=captured_[b].lock()) {
                // Rebuild against the live tree so reparented ancestors receive release.
                const auto liveRoots=roots_;
                for (const auto& root : liveRoots) if (FindPath(Snapshot(root.widget),captured.get(),releasePath)) break;
            } else if (!consumed_[b]) releasePath=hit;
            std::vector<bool> clipped; clipped.reserve(releasePath.size()); bool inside=true;
            for(const auto& widget:releasePath) { inside=inside && InRect(widget.get(),pos); clipped.push_back(inside); }
            for(size_t i=releasePath.size();i>0;--i) {
                auto* widget=releasePath[i-1].get();
                if(Contains(widget) && widget->OnMouseUp({pos,b,clipped[i-1]})) { consumed_[b]=true; break; }
            }
        }
        if (consumed_[b]) { out.down[b]=out.pressed[b]=out.released[b]=false; out.world.ClearMouseButton(b); }
        if (raw.released[b] || !raw.down[b]) { ClearCapture(b); consumed_[b]=false; }
    }
    // Snapshots contain separate key and character arrays. Apply all Tab moves
    // first so the remaining keys and characters share a single focus target.
    if (!raw.keyboardBlocked) {
        out.keyDowns.erase(std::remove_if(out.keyDowns.begin(),out.keyDowns.end(),[&](const FKeyEvent& e) {
            if (e.key!=GLFW_KEY_TAB || !FocusedWidget()) return false;
            std::vector<std::shared_ptr<UWidget>> all;
            for (const auto& tree : trees) Flatten(tree,all);
            all.erase(std::remove_if(all.begin(),all.end(),[&](const auto& w) { return !Contains(w.get()) || !w->IsFocusable() || w->visibility!=EVisibility::Visible; }),all.end());
            if (all.empty()) return false;
            auto it=std::find_if(all.begin(),all.end(),[&](const auto& w){return w.get()==FocusedWidget();});
            size_t index=it==all.end() ? ((e.mods & GLFW_MOD_SHIFT) ? 0 : all.size()-1) : size_t(it-all.begin());
            index=(e.mods & GLFW_MOD_SHIFT) ? (index+all.size()-1)%all.size() : (index+1)%all.size();
            SetFocus(all[index].get()); consumedKeys_[e.key]=true; out.world.ClearKey(e.key); return true;
        }),out.keyDowns.end());
    }
    Path keyPath;
    UWidget* focus = FocusedWidget();
    const bool textWasFocused=dynamic_cast<UEditableText*>(focus)!=nullptr;
    for (const auto& tree : trees) if (FindPath(tree, focus, keyPath)) break;
    bool textDismissed=false;
    auto eraseHandled=[&](std::vector<FKeyEvent>& events,bool down) {
        events.erase(std::remove_if(events.begin(),events.end(),[&](const FKeyEvent& e) {
            bool handled=raw.keyboardBlocked;
            if (textDismissed && e.key!=GLFW_KEY_TAB) handled=true;
             else if (!raw.keyboardBlocked && down && e.key==GLFW_KEY_ESCAPE && dynamic_cast<UEditableText*>(FocusedWidget())) {
                SetFocus(nullptr); textDismissed=true; handled=true;
            } else if (!raw.keyboardBlocked) handled=bubble(keyPath,[&](UWidget* w){return down ? w->OnKeyDown(e) : w->OnKeyUp(e);});
            if (e.key>=0 && e.key<349) {
                if (down) consumedKeys_[e.key]=handled || textFocusedAtFrameStart;
                else { handled=handled || consumedKeys_[e.key]; consumedKeys_[e.key]=false; }
                if (handled) out.world.ClearKey(e.key);
            }
            return handled || raw.keyboardBlocked;
        }),events.end());
    };
    eraseHandled(out.keyDowns,true); eraseHandled(out.keyUps,false);
    hasConsumedKeys_=false;
    for (int k=0;k<349;++k) if (consumedKeys_[k]) { out.world.ClearKey(k); hasConsumedKeys_=true; }
    out.chars.erase(std::remove_if(out.chars.begin(),out.chars.end(),[&](unsigned c){return textDismissed || (textFocusedAtFrameStart && focus!=focusedAtFrameStart) || bubble(keyPath,[&](UWidget* w){return w->OnChar(c);});}),out.chars.end());
    if (textFocusedAtFrameStart || textWasFocused) for (int k=0;k<349;++k) out.world.ClearKey(k);
    out.world.SetCharacters(out.chars);
    return out;
}
