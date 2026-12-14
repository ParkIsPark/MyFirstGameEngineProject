#include "FWidgetApplication.h"
#include "UCanvasPanel.h"
#include <cassert>
#include <cmath>
#include <iostream>
struct Probe : UCanvasPanel {
    int downs=0, ups=0, keys=0, paints=0, clicks=0; bool handle=false, focusable=false, armed=false; float dt=0;
    bool OnMouseDown(const FPointerEvent&) override { ++downs; armed=true; return handle; }
    bool OnMouseUp(const FPointerEvent& e) override { ++ups; const auto g=Geometry(); if(armed && e.pos.x>=g.pos.x && e.pos.y>=g.pos.y && e.pos.x<g.pos.x+g.size.x && e.pos.y<g.pos.y+g.size.y) ++clicks; armed=false; return handle; }
    bool OnKeyDown(const FKeyEvent&) override { ++keys; return handle; }
    bool IsFocusable() const override { return focusable; }
    bool OnChar(unsigned) override { return handle; }
    void Tick(float v) override { dt=v; }
    void Paint(FWidgetDrawList&) const override { ++const_cast<Probe*>(this)->paints; }
};
int main() {
    FWidgetApplication app; app.SetViewportRect({100,50},{1280,720});
    auto root=std::make_shared<Probe>(); auto a=std::make_shared<Probe>(); auto b=std::make_shared<Probe>();
    FCanvasSlot corner; corner.anchors.min=corner.anchors.max={1,0}; corner.offsets={-210,10,200,40};
    root->AddChild(a,corner); app.AddToViewport(root); assert(a->Geometry().pos.x==1070 && a->Geometry().size.x==200);
    app.SetViewportRect({100,50},{1920,1080}); assert(a->Geometry().pos.x==1710);
    app.SetViewportRect({100,50},{1280,720});
    auto stretch=std::make_shared<Probe>(); FCanvasSlot stretched; stretched.anchors.max={1,1}; stretched.offsets={10,20,30,40};
    root->AddChild(stretch,stretched); assert(stretch->Geometry().size.x==0); app.SetViewportRect({100,50},{1280,720});
    assert(stretch->Geometry().pos.x==10 && stretch->Geometry().size.x==1240 && stretch->Geometry().size.y==660);
    root->RemoveChild(stretch.get());
    FCanvasSlot overlay=corner; overlay.zOrder=1; root->AddChild(b,overlay); b->handle=true; b->focusable=true;
    FInputSnapshot in; in.cursor={1180,70}; in.down[0]=in.pressed[0]=true; auto out=app.RouteInput(in); assert(b->downs==1 && a->downs==0 && root->downs==0 && !out.pressed[0]);
    in.pressed[0]=false; in.down[0]=false; in.released[0]=true; app.RouteInput(in); assert(b->clicks==1);
    in={}; in.cursor={1180,70}; in.keyDowns.push_back({81,0}); app.RouteInput(in); assert(b->keys==1 && root->keys==0);
    b->visibility=EVisibility::HitTestInvisible; app.Tick(); assert(b->paints==1); in={}; in.cursor={1180,70}; in.down[0]=in.pressed[0]=true; app.RouteInput(in); assert(a->downs==1);
    a->visibility=EVisibility::Collapsed; int painted=a->paints; app.Tick(); assert(a->paints==painted);
    double t=0; app.SetTimeSourceForTest([&]{return t;}); app.Tick(); t+=1.0/60; app.Tick(); assert(std::abs(root->dt-1.f/60.f)<.0001f); t+=5; app.Tick(); assert(std::abs(root->dt-.1f)<.0001f);
    // A press released outside is captured by the original target and never clicks.
    b->visibility=EVisibility::Visible; in={}; in.cursor={1180,70}; in.down[0]=in.pressed[0]=true; app.RouteInput(in);
    in={}; in.cursor={400,400}; in.released[0]=true; app.RouteInput(in); assert(b->clicks==1);
    // Keys bubble from the focused child and stop at the first handler.
    b->handle=false; root->handle=true; in={}; in.cursor={1180,70}; in.down[0]=in.pressed[0]=true; app.RouteInput(in);
    int beforeRoot=root->keys, beforeB=b->keys; in={}; in.keyDowns={{81,0},{256,0}}; out=app.RouteInput(in);
    assert(out.keyDowns.empty() && b->keys==beforeB+2 && root->keys==beforeRoot+2);
    in={}; in.chars={233}; in.world.SetCharacters(in.chars); out=app.RouteInput(in); assert(out.chars.empty() && out.world.Characters().empty());
    app.SetFocus(nullptr); in={}; in.keyDowns={{81,0}}; out=app.RouteInput(in); assert(out.keyDowns.size()==1);
    // A press over an unhandled, empty region remains available to the game.
    root->handle=false; in={}; in.cursor={400,400}; in.down[0]=in.pressed[0]=true; out=app.RouteInput(in); assert(out.pressed[0]);
    // Distinct targets: the release is delivered to the pressed widget, outside its bounds.
    FWidgetApplication clicks; clicks.SetViewportRect({0,0},{300,100});
    auto panel=std::make_shared<UCanvasPanel>(); auto left=std::make_shared<Probe>(); auto right=std::make_shared<Probe>();
    left->handle=right->handle=true; FCanvasSlot l, r; l.offsets={0,0,80,80}; r.offsets={120,0,80,80};
    panel->AddChild(left,l); panel->AddChild(right,r); clicks.AddToViewport(panel);
    in={}; in.cursor={20,20}; in.down[0]=in.pressed[0]=true; clicks.RouteInput(in);
    in={}; in.cursor={140,20}; in.released[0]=true; clicks.RouteInput(in); assert(left->clicks==0 && right->clicks==0);
    in={}; in.cursor={20,20}; in.down[0]=in.pressed[0]=true; clicks.RouteInput(in);
    in={}; in.cursor={20,20}; in.released[0]=true; clicks.RouteInput(in); assert(left->clicks==1);
    std::cout << "WidgetCoreTest passed\n";
}
