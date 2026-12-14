#include "FWidgetApplication.h"
#include "UPanelWidget.h"
#include "UCanvasPanel.h"
#define GLFW_DLL
#include <GLFW/glfw3.h>
#include <algorithm>
namespace {
std::vector<UWidget*> Children(UWidget* w) {
    if (auto c=dynamic_cast<UCanvasPanel*>(w)) return c->OrderedChildren();
    std::vector<UWidget*> out; if(auto p=dynamic_cast<UPanelWidget*>(w)) for(auto& c:p->Children()) out.push_back(c.get()); return out;
}
bool Visible(UWidget* w) { return w->visibility==EVisibility::Visible || w->visibility==EVisibility::HitTestInvisible; }
bool InRect(UWidget* w, glm::vec2 p) { auto g=w->Geometry(); return p.x>=g.pos.x && p.y>=g.pos.y && p.x<g.pos.x+g.size.x && p.y<g.pos.y+g.size.y; }
bool Hit(UWidget* w, glm::vec2 pos, std::vector<UWidget*>& path) {
    if(w->visibility!=EVisibility::Visible || !InRect(w,pos)) return false;
    path.push_back(w); auto children=Children(w);
    for(auto it=children.rbegin();it!=children.rend();++it) if(Hit(*it,pos,path)) return true;
    return true;
}
template<class Fn> bool Bubble(const std::vector<UWidget*>& path, Fn fn) {
    for(auto it=path.rbegin();it!=path.rend();++it) if(fn(*it)) return true; return false;
}
std::vector<UWidget*> Path(UWidget* w) { std::vector<UWidget*> p; for(;w;w=w->Parent()) p.push_back(w); std::reverse(p.begin(),p.end()); return p; }
template<class Fn> void Walk(UWidget* w, Fn fn) { if(!Visible(w)) return; fn(w); for(auto c:Children(w)) Walk(c,fn); }
}
void FWidgetApplication::SetViewportRect(glm::vec2 origin, glm::vec2 size) { origin_=origin; size_=size; Layout(); }
void FWidgetApplication::AddToViewport(std::shared_ptr<UWidget> root,int z) {
    if(!root || root->Parent() || Contains(root.get())) return; roots_.push_back({std::move(root),z});
    std::stable_sort(roots_.begin(),roots_.end(),[](const Root&a,const Root&b){return a.z<b.z;}); Layout();
}
void FWidgetApplication::RemoveFromViewport(UWidget* root) {
    hover_.clear(); focused_=nullptr; for(int i=0;i<3;++i) {captured_[i]=nullptr; consumed_[i]=false;}
    roots_.erase(std::remove_if(roots_.begin(),roots_.end(),[root](const Root& r){return r.widget.get()==root;}),roots_.end());
}
bool FWidgetApplication::Contains(UWidget* w) const {
    if(!w) return false; bool found=false; for(auto& r:roots_) Walk(r.widget.get(),[&](UWidget* n){if(n==w) found=true;}); return found;
}
UWidget* FWidgetApplication::FocusedWidget() const { return Contains(focused_) ? focused_ : nullptr; }
void FWidgetApplication::SetFocus(UWidget* w) { focused_=Contains(w) && w->IsFocusable() ? w : nullptr; }
bool FWidgetApplication::HasVisibleWidgets() const { for(auto& r:roots_) if(Visible(r.widget.get())) return true; return false; }
void FWidgetApplication::Layout() { for(auto& r:roots_) { r.widget->geometry_={{0,0},size_}; r.widget->ArrangeChildren(); } }
void FWidgetApplication::Tick() {
    double now=clock_ ? clock_() : glfwGetTime(); float dt=hasTime_ ? static_cast<float>((std::max)(0.0,(std::min)(0.1,now-lastTime_))) : 0.f;
    hasTime_=true; lastTime_=now;
    for(auto& r:roots_) Walk(r.widget.get(),[dt](UWidget* w){w->Tick(dt);});
    Layout(); auto list=std::make_shared<FWidgetDrawList>(); list->viewportSize=size_;
    for(auto& r:roots_) Walk(r.widget.get(),[&](UWidget* w){w->Paint(*list);}); drawList_=std::move(list);
}
FInputSnapshot FWidgetApplication::RouteInput(const FInputSnapshot& raw) {
    Layout(); FInputSnapshot out=raw; glm::vec2 pos=raw.cursor-origin_; std::vector<UWidget*> hit;
    for(auto it=roots_.rbegin();it!=roots_.rend();++it) if(Hit(it->widget.get(),pos,hit)) break;
    for(auto it=hover_.rbegin();it!=hover_.rend();++it) if(Contains(*it) && std::find(hit.begin(),hit.end(),*it)==hit.end()) (*it)->OnMouseLeave();
    for(auto w:hit) if(std::find(hover_.begin(),hover_.end(),w)==hover_.end()) w->OnMouseEnter(); hover_=hit;
    if (Bubble(hit,[&](UWidget* w){return w->OnMouseMove({pos,-1});})) out.world.ClearMouseDelta();
    for(int b=0;b<3;++b) {
        if(raw.pressed[b]) {
            captured_[b]=hit.empty()?nullptr:hit.back();
            UWidget* focus=nullptr; for(auto it=hit.rbegin();it!=hit.rend();++it) if((*it)->IsFocusable()) {focus=*it;break;} SetFocus(focus);
            consumed_[b]=Bubble(hit,[&](UWidget* w){return w->OnMouseDown({pos,b});});
        }
        if(raw.released[b]) {
            auto path=Contains(captured_[b]) ? Path(captured_[b]) : hit;
            consumed_[b]=Bubble(path,[&](UWidget* w){return w->OnMouseUp({pos,b});}) || consumed_[b];
        }
        if(consumed_[b]) {out.down[b]=out.pressed[b]=out.released[b]=false; out.world.ClearMouseButton(b);}
        if(raw.released[b] || !raw.down[b]) { captured_[b]=nullptr; consumed_[b]=false; }
    }
    auto keyPath=Path(FocusedWidget());
    auto eraseHandled=[&](std::vector<FKeyEvent>& events,bool down){events.erase(std::remove_if(events.begin(),events.end(),[&](const FKeyEvent& e){
        bool handled=Bubble(keyPath,[&](UWidget* w){return down?w->OnKeyDown(e):w->OnKeyUp(e);});
        if(e.key>=0 && e.key<349) { if(down) consumedKeys_[e.key]=handled; else {handled=handled||consumedKeys_[e.key]; consumedKeys_[e.key]=false;} if(handled) out.world.ClearKey(e.key); } return handled;
    }),events.end());};
    eraseHandled(out.keyDowns,true); eraseHandled(out.keyUps,false);
    for(int k=0;k<349;++k) if(consumedKeys_[k]) out.world.ClearKey(k);
    out.chars.erase(std::remove_if(out.chars.begin(),out.chars.end(),[&](unsigned c){return Bubble(keyPath,[&](UWidget* w){return w->OnChar(c);});}),out.chars.end());
    out.world.SetCharacters(out.chars);
    return out;
}
