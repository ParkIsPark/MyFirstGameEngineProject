#include "UScrollBar.h"
#include "UButton.h"
#include "USlider.h"
#include "UVerticalBox.h"
#include "UCheckBox.h"
#include "UEditableText.h"
#include "UProgressBar.h"
#include "UImage.h"
#include "FDemoHUD.h"
#include "UTextBlock.h"
#include "FWidgetApplication.h"
#include "UCanvasPanel.h"
#include "FEngineLoop.h"
#define GLFW_INCLUDE_NONE
#define GLFW_DLL
#include <GLFW/glfw3.h>
#include <functional>
#include <cassert>
#ifdef _WIN32
#include <crtdbg.h>
#include <cstdlib>
#endif
#include <cmath>
#include <iostream>
struct FInputStateTestAccess {
    static void SetKey(FInputState& state, int key, bool held) { state.keys_[key]=held; }
    static void SetEdges(FInputState& state, std::vector<FInputEdge> edges) { state.edges_=std::move(edges); state.ApplyEdges(); }
};
struct Probe : UCanvasPanel {
    std::function<void()> onTick, onDown, onEnter; std::vector<int>* order=nullptr; int id=0;
    int downs=0, ups=0, keys=0, paints=0, clicks=0; bool handle=false, focusable=false, armed=false; float dt=0;
    bool OnMouseDown(const FPointerEvent&) override { ++downs; armed=true; if(order) order->push_back(id); if(onDown) onDown(); return handle; }
    void OnMouseEnter() override { if(onEnter) onEnter(); }
    bool IsHitTestable() const override { return true; }
    bool OnMouseUp(const FPointerEvent& e) override { ++ups; const auto g=Geometry(); if(armed && e.pos.x>=g.pos.x && e.pos.y>=g.pos.y && e.pos.x<g.pos.x+g.size.x && e.pos.y<g.pos.y+g.size.y) ++clicks; armed=false; return handle; }
    bool OnKeyDown(const FKeyEvent&) override { ++keys; return handle; }
    bool IsFocusable() const override { return focusable; }
    bool OnChar(unsigned) override { return handle; }
    void Tick(float v) override { dt=v; if(onTick) onTick(); }
    void Paint(FWidgetDrawList&) const override { ++const_cast<Probe*>(this)->paints; }
};
struct ImageLike : UWidget {
    int downs=0, ups=0;
    bool OnMouseDown(const FPointerEvent&) override { ++downs; return false; }
    bool OnMouseUp(const FPointerEvent&) override { ++ups; return false; }
};
struct ReleaseOnly : Probe {
    bool OnMouseDown(const FPointerEvent&) override { ++downs; return false; }
    bool OnMouseUp(const FPointerEvent&) override { ++ups; return true; }
};
struct KeyOrderProbe : Probe {
    std::vector<int> events;
    KeyOrderProbe() { focusable=true; }
    bool OnKeyDown(const FKeyEvent& event) override { events.push_back(event.key); return true; }
    bool OnKeyUp(const FKeyEvent& event) override { events.push_back(-event.key); return true; }
};
struct CaptureProbe : Probe {
    bool OnMouseDown(const FPointerEvent&) override { ++downs; return true; }
    bool OnMouseUp(const FPointerEvent&) override { ++ups; return false; }
};
struct ClearOnCaptureLost : CaptureProbe {
    FWidgetApplication* app = nullptr; int lost = 0;
    void OnMouseCaptureLost() override { ++lost; app->ClearViewport(); }
};
struct CancelOnDown : CaptureProbe {
    int lost=0;
    bool OnMouseDown(const FPointerEvent&) override { ++downs; visibility=EVisibility::Hidden; visibility=EVisibility::Visible; return true; }
    void OnMouseCaptureLost() override { ++lost; }
};
struct TrackingPanel : UCanvasPanel {
    int ups=0; bool OnMouseUp(const FPointerEvent&) override { ++ups; return false; }
};
struct SizedWidget : UWidget { glm::vec2 size; explicit SizedWidget(float h) : size(20,h) {} glm::vec2 DesiredSize() const override { return size; } };
struct BlurClose : Probe {
    FWidgetApplication* app=nullptr; UWidget* root=nullptr; int blurs=0;
    void OnFocusChanged(bool focused) override { if(!focused) { ++blurs; app->RemoveFromViewport(root); } }
};
static void TestRound2() {
    {
        FWidgetApplication app; app.SetViewportRect({0,0},{200,120});
        auto root=std::make_shared<UCanvasPanel>(); auto clip=std::make_shared<UCanvasPanel>(); auto button=std::make_shared<UButton>(); auto check=std::make_shared<UCheckBox>();
        FCanvasSlot slot; slot.offsets={0,0,50,100}; root->AddChild(clip,slot);
        slot.offsets={0,0,100,40}; clip->AddChild(button,slot); slot.offsets={0,50,100,40}; clip->AddChild(check,slot); app.AddToViewport(root);
        int clicks=0; button->OnClicked=[&]{++clicks;};
        auto tap=[&](float downX,float upX,float y) { FInputSnapshot input; input.cursor={downX,y}; input.down[0]=input.pressed[0]=true; app.RouteInput(input); input={}; input.cursor={upX,y}; input.released[0]=true; app.RouteInput(input); };
        tap(25,75,20); tap(25,75,70); assert(clicks==0 && !check->isChecked);
        tap(25,25,20); tap(25,25,70); assert(clicks==1 && check->isChecked);
    }
    {
        FInputState world; std::vector<FInputEdge> edges={{true,0,true,0,{10,10}},{false,GLFW_KEY_A,true,0,{10,10}},
            {true,0,false,0,{10,10}},{false,GLFW_KEY_A,false,0,{10,10}}};
        FInputStateTestAccess::SetEdges(world,edges);
        assert(!world.MouseButton(0) && world.MousePressed(0) && world.MouseReleased(0) && world.KeyPressed(GLFW_KEY_A) && world.KeyReleased(GLFW_KEY_A));
        FWidgetApplication empty; FInputSnapshot untouched; untouched.world=world; untouched.edges=edges;
        auto game=empty.RouteInput(untouched); assert(game.world.Edges().size()==4 && game.world.MousePressed(0) && game.world.MouseReleased(0));
        FWidgetApplication app; app.SetViewportRect({0,0},{200,100}); auto panel=std::make_shared<UCanvasPanel>();
        auto button=std::make_shared<UButton>(); FCanvasSlot s; s.offsets={0,0,50,50}; panel->AddChild(button,s); app.AddToViewport(panel);
        int clicks=0; button->OnClicked=[&]{++clicks;}; FInputSnapshot input; input.cursor={150,10}; input.edges=edges; input.world=world;
        input.pressed[0]=input.released[0]=true; input.keyDowns={{GLFW_KEY_A,0}}; input.keyUps={{GLFW_KEY_A,0}};
        auto routed=app.RouteInput(input); assert(clicks==1 && !routed.world.MousePressed(0) && !routed.world.MouseReleased(0));
        FWidgetApplication keys; keys.SetViewportRect({0,0},{100,100}); auto probe=std::make_shared<KeyOrderProbe>(); keys.AddToViewport(probe); keys.SetFocus(probe.get());
        FInputSnapshot keyInput; keyInput.edges={{false,GLFW_KEY_A,true,0,{}},{false,GLFW_KEY_A,false,0,{}},{false,GLFW_KEY_B,true,0,{}},{false,GLFW_KEY_B,false,0,{}}};
        FInputStateTestAccess::SetEdges(keyInput.world,keyInput.edges); keys.RouteInput(keyInput);
        assert((probe->events==std::vector<int>{GLFW_KEY_A,-GLFW_KEY_A,GLFW_KEY_B,-GLFW_KEY_B}));
    }
    {
        FWidgetApplication app; app.SetViewportRect({0,0},{200,100}); auto panel=std::make_shared<UCanvasPanel>();
        auto button=std::make_shared<UButton>(); FCanvasSlot s; s.offsets={0,0,50,50}; panel->AddChild(button,s); app.AddToViewport(panel);
        int clicks=0; button->OnClicked=[&]{++clicks;};
        FInputSnapshot input; input.cursor={150,10}; input.edges={{true,0,true,0,{10,10}},{true,0,false,0,{10,10}},{true,0,true,0,{150,10}},{true,0,false,0,{150,10}}};
        FInputStateTestAccess::SetEdges(input.world,input.edges); input.pressed[0]=input.released[0]=true;
        auto routed=app.RouteInput(input); assert(clicks==1 && routed.world.MousePressed(0) && routed.world.MouseReleased(0));
        assert(routed.world.Edges().size()==2 && routed.world.Edges()[0].cursor.x==150);
        FInputSnapshot exit; exit.cursor={250,10}; exit.perEventPointer=true;
        exit.edges={{true,0,true,0,{10,10}},{true,0,false,0,{10,10}}}; FInputStateTestAccess::SetEdges(exit.world,exit.edges); exit.pressed[0]=exit.released[0]=true;
        FilterEditorWidgetInput(exit,false,false,true,false); app.RouteInput(exit); assert(clicks==2);
    }
    {
        FWidgetApplication app; app.SetViewportRect({0,0},{100,100}); auto edit=std::make_shared<UEditableText>(); app.AddToViewport(edit); app.SetFocus(edit.get());
        std::string committed; edit->OnTextCommitted=[&](const std::string& value){ committed=value; };
        FInputSnapshot input; input.edges={{false,'x',false,0,{10,10},true},{false,GLFW_KEY_ENTER,true,0,{10,10}}}; input.chars={'x'}; input.keyDowns={{GLFW_KEY_ENTER,0}};
        FInputStateTestAccess::SetEdges(input.world,input.edges); app.RouteInput(input); assert(committed=="x");
    }
    FWidgetApplication app; app.SetViewportRect({0,0},{300,400});
    auto panel=std::make_shared<UCanvasPanel>(); auto button=std::make_shared<UButton>(); auto edit=std::make_shared<UEditableText>();
    FCanvasSlot slot; slot.offsets={0,0,100,30}; panel->AddChild(button,slot); slot.offsets={0,40,100,30}; panel->AddChild(edit,slot); app.AddToViewport(panel);
    app.SetFocus(button.get()); FInputSnapshot in; in.keyDowns={{GLFW_KEY_Q,0},{GLFW_KEY_TAB,0}}; in.chars={'q'}; FInputStateTestAccess::SetKey(in.world,GLFW_KEY_Q,true);
    auto out=app.RouteInput(in); assert(app.FocusedWidget()==edit.get() && edit->text=="q" && !ShouldQuitGame(out.world) && out.chars.empty());
    in={}; in.keyUps={{GLFW_KEY_Q,0},{GLFW_KEY_TAB,0}}; app.RouteInput(in);
    in={}; in.keyDowns={{GLFW_KEY_Q,0},{GLFW_KEY_TAB,0}}; in.chars={'q'}; FInputStateTestAccess::SetKey(in.world,GLFW_KEY_Q,true);
    out=app.RouteInput(in); assert(app.FocusedWidget()==button.get() && !out.world.Key(GLFW_KEY_Q) && !ShouldQuitGame(out.world) && out.chars.empty() && out.world.Characters().empty() && edit->text=="q");
    in.keyDowns.clear(); in.chars.clear(); out=app.RouteInput(in); assert(!out.world.Key(GLFW_KEY_Q) && !ShouldQuitGame(out.world));
    in={}; in.keyUps={{GLFW_KEY_Q,0},{GLFW_KEY_TAB,0}}; app.RouteInput(in);
    app.SetFocus(edit.get()); in={}; in.keyDowns={{GLFW_KEY_TAB,0},{GLFW_KEY_ESCAPE,0}}; FInputStateTestAccess::SetKey(in.world,GLFW_KEY_ESCAPE,true);
    out=app.RouteInput(in); assert(app.FocusedWidget()==button.get() && !out.world.Key(GLFW_KEY_ESCAPE) && !ShouldQuitGame(out.world));
    app.SetFocus(edit.get()); edit->text="abc"; in={}; in.keyDowns={{GLFW_KEY_HOME,0}}; app.RouteInput(in);
    in={}; in.cursor={10,50}; in.down[0]=in.pressed[0]=true; app.RouteInput(in); in={}; in.chars={'x'}; app.RouteInput(in); assert(edit->text=="xabc");
    FWidgetApplication close; close.SetViewportRect({0,0},{100,100}); auto closer=std::make_shared<BlurClose>(); closer->focusable=true; closer->app=&close; closer->root=closer.get(); close.AddToViewport(closer); close.SetFocus(closer.get()); close.SetFocus(nullptr); assert(closer->blurs==1 && !close.HasRoots());
    FWidgetApplication layout; layout.SetViewportRect({0,0},{100,80}); auto b=std::make_shared<UButton>(); auto image=std::make_shared<UImage>(); b->AddChild(image); layout.AddToViewport(b); assert(image->Geometry().size==glm::vec2(100,80));
    auto demo=FDemoHUD::Create(); auto field=std::dynamic_pointer_cast<UEditableText>(demo->Children().back()); assert(field && field->text.empty() && field->hintText=="Type here");
    FWidgetApplication demoApp; demoApp.SetViewportRect({0,0},{300,500}); demoApp.AddToViewport(demo); assert(demo->Children()[1]->Geometry().pos.y>demo->Children()[2]->Geometry().pos.y+demo->Children()[2]->Geometry().size.y);
    auto font=std::make_shared<FWidgetFontAtlas>(); assert(font->AddFont("Content/Engine/Fonts/Inter-Regular.ttf")); UTextBlock text; text.font=font; text.text="jW"; auto bounds=text.DesiredSize(); FWidgetDrawList list; text.PaintAt(list,{{0,0},bounds}); for(const auto& e:list.elements) assert(e.pos.x>=0 && e.pos.x+e.size.x<=bounds.x+.001f);
}
static void TestU3() {
    FWidgetApplication app; app.SetViewportRect({100,50},{400,300}); auto panel=std::make_shared<UCanvasPanel>();
    auto button=std::make_shared<UButton>(); FCanvasSlot slot; slot.offsets={10,10,80,30}; panel->AddChild(button,slot);
    auto slider=std::make_shared<USlider>(); slot.offsets={10,50,100,20}; panel->AddChild(slider,slot);
    auto edit=std::make_shared<UEditableText>(); slot.offsets={10,80,100,20}; panel->AddChild(edit,slot);
    auto check=std::make_shared<UCheckBox>(); slot.offsets={10,110,20,20}; panel->AddChild(check,slot);
    app.AddToViewport(panel); int clicks=0; button->OnClicked=[&] { ++clicks; };
    FInputSnapshot in; in.cursor={120,70}; in.pressed[0]=in.down[0]=true; auto out=app.RouteInput(in); assert(!out.pressed[0]);
    in={}; in.cursor={120,70}; in.released[0]=true; app.RouteInput(in); assert(clicks==1);
    in={}; in.cursor={120,70}; in.down[0]=in.pressed[0]=true; app.RouteInput(in);
    in={}; in.cursor={300,200}; in.released[0]=true; app.RouteInput(in); assert(clicks==1);
    int changes=0; slider->OnValueChanged=[&](float) { ++changes; };
    in={}; in.cursor={120,105}; in.down[0]=in.pressed[0]=true; app.RouteInput(in);
    in={}; in.cursor={350,105}; in.down[0]=true; app.RouteInput(in); assert(slider->value==1.f);
    in={}; in.cursor={350,105}; in.down[0]=true; app.RouteInput(in); assert(changes==2);
    in={}; in.cursor={350,105}; in.released[0]=true; app.RouteInput(in);
    in={}; in.cursor={160,105}; in.down[0]=in.pressed[0]=true; app.RouteInput(in);
    const float beforeCancel=slider->value; const int changesBeforeCancel=changes;
    in={}; in.cursor={160,105}; in.released[0]=true; FilterWidgetInputSnapshot(in,true,false); app.RouteInput(in);
    assert(slider->value==beforeCancel && changes==changesBeforeCancel);
    in={}; in.cursor={160,105}; in.down[0]=in.pressed[0]=true; app.RouteInput(in);
    in={}; in.cursor={-1.0e9f,-1.0e9f}; in.released[0]=true; in.pointerCancelled=true; app.RouteInput(in);
    assert(slider->value==beforeCancel && changes==changesBeforeCancel);
    in={}; in.cursor={120,140}; in.down[0]=in.pressed[0]=true; app.RouteInput(in);
    in={}; in.keyDowns={{GLFW_KEY_Q,0},{GLFW_KEY_W,0}}; FInputStateTestAccess::SetKey(in.world,GLFW_KEY_Q,true); FInputStateTestAccess::SetKey(in.world,GLFW_KEY_W,true);
    out=app.RouteInput(in); assert(out.keyDowns.empty() && !out.world.Key(GLFW_KEY_Q) && !out.world.Key(GLFW_KEY_W));
    in={}; FInputStateTestAccess::SetKey(in.world,GLFW_KEY_W,true); out=app.RouteInput(in); assert(!out.world.Key(GLFW_KEY_W));
    in={}; in.keyDowns={{GLFW_KEY_ESCAPE,0},{GLFW_KEY_Q,0}}; in.chars={'q'}; FInputStateTestAccess::SetKey(in.world,GLFW_KEY_ESCAPE,true); FInputStateTestAccess::SetKey(in.world,GLFW_KEY_Q,true); out=app.RouteInput(in); assert(out.keyDowns.empty() && out.chars.empty() && !out.world.Key(GLFW_KEY_ESCAPE) && !out.world.Key(GLFW_KEY_Q) && !app.FocusedWidget());
    in={}; in.keyDowns={{GLFW_KEY_TAB,0}}; FInputStateTestAccess::SetKey(in.world,GLFW_KEY_TAB,true); out=app.RouteInput(in); assert(out.keyDowns.size()==1 && out.world.Key(GLFW_KEY_TAB));
    app.SetFocus(edit.get());
    std::string committed; edit->OnTextCommitted=[&](std::string t){committed=t;};
    in={}; in.chars={'h',233}; app.RouteInput(in); in={}; in.keyDowns={{259,0},{257,0}}; app.RouteInput(in); assert(committed=="h");
    in={}; in.keyDowns={{GLFW_KEY_HOME,0}}; app.RouteInput(in); in={}; in.chars={233}; app.RouteInput(in); in={}; in.keyDowns={{GLFW_KEY_DELETE,0}}; app.RouteInput(in); assert(edit->text=="\xc3\xa9");
    FWidgetDrawList focusedDraw; edit->Paint(focusedDraw); assert(focusedDraw.elements.size()==2); app.SetFocus(nullptr); FWidgetDrawList blurredDraw; edit->Paint(blurredDraw); assert(blurredDraw.elements.size()==1);
    in={}; in.cursor={115,165}; in.down[0]=in.pressed[0]=true; app.RouteInput(in);
    in={}; in.cursor={115,165}; in.released[0]=true; app.RouteInput(in); assert(check->isChecked);
    auto vertical=std::make_shared<UVerticalBox>(); vertical->padding=4; auto a=std::make_shared<SizedWidget>(20); auto b=std::make_shared<SizedWidget>(30); auto c=std::make_shared<SizedWidget>(40); vertical->AddChild(a); vertical->AddChild(b); vertical->AddChild(c);
    FWidgetApplication layout; layout.SetViewportRect({0,0},{200,200}); layout.AddToViewport(vertical); assert(a->Geometry().pos.y==0 && b->Geometry().pos.y==24 && c->Geometry().pos.y==58);
    auto progress=std::make_shared<UProgressBar>(); progress->radial=true; progress->percent=.65f; FWidgetApplication draw; draw.SetViewportRect({0,0},{100,100}); draw.AddToViewport(progress); draw.Tick(); assert(draw.TakeDrawList()->elements.back().ringFill==.65f);
    UScrollBar scroll; scroll.thumbSize=2.f; FWidgetApplication scrollApp; scrollApp.SetViewportRect({0,0},{20,100}); scrollApp.AddToViewport(std::make_shared<UScrollBar>(scroll)); scrollApp.Tick(); assert(scrollApp.TakeDrawList()->elements.back().size.y==100);
    FWidgetDrawList clipping; clipping.PushClip({0,0,50,50}); clipping.PushClip({20,10,80,70}); clipping.elements.emplace_back(); clipping.ApplyClip(0); assert(clipping.elements[0].clipEnabled && clipping.elements[0].clip==glm::vec4(20,10,50,50)); clipping.PopClip(); clipping.PopClip();
    UTextBlock text; FWidgetDrawList list; text.Paint(list); text.text="missing"; text.Paint(list); text.Paint(list);
    app.SetFocus(button.get()); in={}; in.keyDowns={{258,0}}; app.RouteInput(in); assert(app.FocusedWidget()==slider.get());
    // Detached and destroyed widgets leave weak control blocks in focus/hover until cleared.
    FWidgetApplication reload; reload.SetViewportRect({0,0},{100,100}); auto tree=std::make_shared<UCanvasPanel>();
    auto token=std::make_shared<int>(1); std::weak_ptr<int> witness=token;
    auto detached=std::shared_ptr<Probe>(new Probe, [hold=token](Probe* p){ delete p; }); token.reset(); detached->focusable=true; detached->handle=true;
    FCanvasSlot fullSlot; fullSlot.offsets={0,0,100,100}; tree->AddChild(detached,fullSlot); reload.AddToViewport(tree);
    in={}; in.cursor={10,10}; in.down[0]=in.pressed[0]=true; reload.RouteInput(in);
    tree->RemoveChild(detached.get()); detached.reset(); assert(!witness.expired());
    reload.ClearViewport(); assert(witness.expired() && !reload.FocusedWidget() && !reload.NeedsInputRouting());

}
int main() {
#ifdef _WIN32
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE); _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    TestRound2();
    TestU3();
    FWidgetApplication emptyApp; emptyApp.Tick(); assert(!emptyApp.NeedsInputRouting() && !emptyApp.TakeDrawList());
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

    // Three-level bubble order: leaf, parent handler, no root callback.
    FWidgetApplication bubbleApp; bubbleApp.SetViewportRect({0,0},{200,200});
    auto top=std::make_shared<Probe>(); auto middle=std::make_shared<Probe>(); auto leaf=std::make_shared<Probe>();
    FCanvasSlot full; full.offsets={0,0,200,200}; std::vector<int> order;
    top->id=1; middle->id=2; leaf->id=3; top->order=middle->order=leaf->order=&order; middle->handle=true;
    top->AddChild(middle,full); middle->AddChild(leaf,full); bubbleApp.AddToViewport(top);
    in={}; in.cursor={20,20}; in.down[0]=in.pressed[0]=true; bubbleApp.RouteInput(in);
    assert((order==std::vector<int>{3,2}));
    leaf->visibility=EVisibility::Collapsed; middle->handle=false; order.clear(); bubbleApp.Tick(); int oldPaint=leaf->paints;
    bubbleApp.RouteInput(in); bubbleApp.Tick(); assert(leaf->paints==oldPaint && leaf->downs==1);

    // Both quit keys remain suppressed for held frames after the handling edge.
    FWidgetApplication keys; keys.SetViewportRect({0,0},{100,100}); auto keyWidget=std::make_shared<Probe>();
    keyWidget->handle=true; keyWidget->focusable=true; keys.AddToViewport(keyWidget); keys.SetFocus(keyWidget.get());
    for (int key : {GLFW_KEY_Q, GLFW_KEY_ESCAPE}) {
        in={}; in.keyDowns={{key,0}}; FInputStateTestAccess::SetKey(in.world,key,true); out=keys.RouteInput(in);
        assert(!out.world.Key(key) && !ShouldQuitGame(out.world));
        in.keyDowns.clear(); out=keys.RouteInput(in); assert(!out.world.Key(key) && !ShouldQuitGame(out.world));
        in={}; in.keyUps={{key,0}}; keys.RouteInput(in);
        keys.SetFocus(nullptr); in={}; in.keyDowns={{key,0}}; FInputStateTestAccess::SetKey(in.world,key,true);
        out=keys.RouteInput(in); assert(out.world.Key(key) && ShouldQuitGame(out.world)); keys.SetFocus(keyWidget.get());
    }
    in={}; in.chars={233}; in.keyDowns={{GLFW_KEY_Q,0}}; in.cursor={10,10}; in.down[0]=in.pressed[0]=true;
    FilterWidgetInputSnapshot(in,false,false); int before=keyWidget->downs, beforeKeys=keyWidget->keys;
    out=keys.RouteInput(in); assert(keyWidget->downs==before && keyWidget->keys==beforeKeys && out.chars.empty());

    // The editor gains focus on the current click before ImGui updates its capture flags.
    keys.SetFocus(keyWidget.get()); in={}; in.cursor={10,10}; in.down[0]=in.pressed[0]=true;
    in.keyDowns={{GLFW_KEY_Q,0}}; in.chars={'q'}; beforeKeys=keyWidget->keys;
    FilterEditorWidgetInput(in,false,false,true,false); out=keys.RouteInput(in);
    assert(in.keyboardBlocked && keyWidget->keys==beforeKeys && out.chars.empty());
    in={}; in.keyDowns={{GLFW_KEY_TAB,0},{GLFW_KEY_Q,0}}; in.chars={'q'};
    FilterEditorWidgetInput(in,false,false,true,true); assert(in.keyboardBlocked && in.chars.empty() && in.keyDowns.empty());
    in={}; in.keyDowns={{GLFW_KEY_ENTER,0},{GLFW_KEY_Q,0}}; in.chars={'q'};
    FilterEditorWidgetInput(in,false,false,true,true,true); assert(in.keyboardBlocked && in.chars.empty() && in.keyDowns.empty());
    in={}; in.keyDowns={{GLFW_KEY_Q,0}}; in.chars={'q'};
    FilterEditorWidgetInput(in,false,false,true,true,false,true); assert(in.keyboardBlocked && in.chars.empty() && in.keyDowns.empty());

    // A release intercepted by an ImGui overlay still cancels the UI capture.
    FWidgetApplication blockedPointer; blockedPointer.SetViewportRect({0,0},{100,100});
    auto pressedWidget=std::make_shared<Probe>(); pressedWidget->handle=true; blockedPointer.AddToViewport(pressedWidget);
    in={}; in.cursor={10,10}; in.down[0]=in.pressed[0]=true; blockedPointer.RouteInput(in);
    in={}; in.cursor={10,10}; in.released[0]=true; FilterWidgetInputSnapshot(in,true,false); out=blockedPointer.RouteInput(in);
    assert(pressedWidget->ups==0 && pressedWidget->clicks==0 && !out.released[0]);

    // Empty panels pass hits through; a visible unhandled backdrop blocks lower widgets.
    FWidgetApplication layers; layers.SetViewportRect({0,0},{200,200});
    auto hud=std::make_shared<UCanvasPanel>(); auto hudButton=std::make_shared<Probe>(); hudButton->handle=true;
    hud->AddChild(hudButton,full); layers.AddToViewport(hud,0);
    auto menu=std::make_shared<UCanvasPanel>(); auto empty=std::make_shared<UCanvasPanel>();
    menu->AddChild(empty,full); layers.AddToViewport(menu,1);
    in={}; in.cursor={30,30}; in.down[0]=in.pressed[0]=true; layers.RouteInput(in); assert(hudButton->downs==1);
    auto overlayPanel=std::make_shared<UCanvasPanel>(); FCanvasSlot high=full; high.zOrder=10; hud->AddChild(overlayPanel,high);
    layers.RouteInput(in); assert(hudButton->downs==2);
    auto unhandled=std::make_shared<ImageLike>(); menu->AddChild(unhandled,full);
    layers.RouteInput(in); assert(unhandled->downs==1 && hudButton->downs==2);
    unhandled->visibility=EVisibility::HitTestInvisible;
    layers.RouteInput(in); assert(hudButton->downs==3);
    unhandled->visibility=EVisibility::Collapsed;
    layers.RouteInput(in); assert(hudButton->downs==4);

    FWidgetApplication siblings; siblings.SetViewportRect({0,0},{200,200});
    auto common=std::make_shared<Probe>(); auto lowerSibling=std::make_shared<Probe>(); auto upperSibling=std::make_shared<Probe>();
    lowerSibling->handle=true; FCanvasSlot upperSlot=full; upperSlot.zOrder=1;
    common->AddChild(lowerSibling,full); common->AddChild(upperSibling,upperSlot); siblings.AddToViewport(common);
    in={}; in.cursor={30,30}; in.down[0]=in.pressed[0]=true; siblings.RouteInput(in);
    assert(upperSibling->downs==1 && lowerSibling->downs==0 && common->downs==1);

    FWidgetApplication releaseLayers; releaseLayers.SetViewportRect({0,0},{200,200});
    auto lowerRelease=std::make_shared<ReleaseOnly>(); auto upperRelease=std::make_shared<Probe>();
    releaseLayers.AddToViewport(lowerRelease,0); releaseLayers.AddToViewport(upperRelease,1);
    in={}; in.cursor={30,30}; in.down[0]=in.pressed[0]=true; out=releaseLayers.RouteInput(in); assert(out.pressed[0]);
    in={}; in.cursor={30,30}; in.released[0]=true; out=releaseLayers.RouteInput(in);
    assert(upperRelease->ups==1 && lowerRelease->ups==0 && out.released[0]);

    // Capture is weak and is invalidated on removal, root removal, or hidden/collapsed state.
    {
        FWidgetApplication app; app.SetViewportRect({0,0},{200,200}); auto widget=std::make_shared<CancelOnDown>(); app.AddToViewport(widget);
        in={}; in.cursor={20,20}; in.down[0]=in.pressed[0]=true; app.RouteInput(in); assert(widget->lost==1);
        in={}; in.cursor={20,20}; in.released[0]=true; app.RouteInput(in); assert(widget->ups==0 && widget->lost==1);
    }
    {
        FWidgetApplication app; app.SetViewportRect({0,0},{200,200}); auto parent=std::make_shared<CaptureProbe>(); auto child=std::make_shared<Probe>();
        parent->AddChild(child,full); app.AddToViewport(parent);
        in={}; in.cursor={20,20}; in.down[0]=in.pressed[0]=true; app.RouteInput(in);
        in={}; in.cursor={300,300}; in.released[0]=true; app.RouteInput(in);
        assert(child->downs==1 && parent->downs==1 && parent->ups==1 && child->ups==0);
    }
    {
        FWidgetApplication app; app.SetViewportRect({0,0},{200,200});
        auto widget=std::make_shared<ClearOnCaptureLost>(); widget->app=&app; app.AddToViewport(widget);
        in={}; in.cursor={20,20}; in.down[0]=in.pressed[0]=true; app.RouteInput(in);
        app.ClearViewport(); assert(widget->lost==1 && !app.HasRoots());
    }
    FWidgetApplication lifetime; lifetime.SetViewportRect({0,0},{200,200});
    auto lifeRoot=std::make_shared<UCanvasPanel>(); auto lifeWidget=std::make_shared<Probe>();
    lifeWidget->handle=true; lifeRoot->AddChild(lifeWidget,full); lifetime.AddToViewport(lifeRoot);
    in={}; in.cursor={20,20}; in.down[0]=in.pressed[0]=true; lifetime.RouteInput(in);
    std::weak_ptr<Probe> weakLife=lifeWidget; lifeRoot->RemoveChild(lifeWidget.get()); lifeWidget.reset(); assert(weakLife.expired());
    in={}; in.released[0]=true; out=lifetime.RouteInput(in); assert(!out.released[0]);
    for (EVisibility hidden : {EVisibility::Hidden, EVisibility::Collapsed}) {
        auto widget=std::make_shared<Probe>(); widget->handle=true; lifeRoot->AddChild(widget,full);
        in={}; in.cursor={20,20}; in.down[0]=in.pressed[0]=true; lifetime.RouteInput(in);
        widget->visibility=hidden; widget->visibility=EVisibility::Visible; // No intervening frame.
        in={}; in.cursor={20,20}; in.released[0]=true; out=lifetime.RouteInput(in);
        assert(widget->ups==0 && !out.released[0]); lifeRoot->RemoveChild(widget.get());
    }
    auto movedWidget=std::make_shared<Probe>(); movedWidget->handle=true; movedWidget->focusable=true; lifeRoot->AddChild(movedWidget,full);
    in={}; in.cursor={20,20}; in.down[0]=in.pressed[0]=true; lifetime.RouteInput(in);
    lifeRoot->RemoveChild(movedWidget.get()); lifeRoot->AddChild(movedWidget,full);
    in={}; in.cursor={20,20}; in.released[0]=true; lifetime.RouteInput(in); assert(movedWidget->ups==0);
    in={}; in.cursor={20,20}; in.down[0]=in.pressed[0]=true; lifetime.RouteInput(in);
    auto unrelated=std::make_shared<UCanvasPanel>(); lifetime.AddToViewport(unrelated,1); lifetime.RemoveFromViewport(unrelated.get());
    assert(lifetime.FocusedWidget()==movedWidget.get());
    in={}; in.cursor={20,20}; in.released[0]=true; lifetime.RouteInput(in); assert(movedWidget->ups==1);
    in={}; in.cursor={20,20}; in.down[0]=in.pressed[0]=true; lifetime.RouteInput(in);
    lifetime.RemoveFromViewport(lifeRoot.get()); in={}; in.released[0]=true; lifetime.RouteInput(in);
    assert(!lifetime.NeedsInputRouting() && movedWidget->ups==1);

    // Reparent an ancestor while the target stays attached: release bubbles through the current ancestry.
    FWidgetApplication ancestry; ancestry.SetViewportRect({0,0},{200,200});
    auto ancestryRoot=std::make_shared<UCanvasPanel>(); auto oldParent=std::make_shared<TrackingPanel>();
    auto newParent=std::make_shared<TrackingPanel>(); auto movingPanel=std::make_shared<UCanvasPanel>();
    auto capturedChild=std::make_shared<CaptureProbe>(); movingPanel->AddChild(capturedChild,full);
    oldParent->AddChild(movingPanel,full); ancestryRoot->AddChild(oldParent,full); ancestryRoot->AddChild(newParent,full); ancestry.AddToViewport(ancestryRoot);
    in={}; in.cursor={20,20}; in.down[0]=in.pressed[0]=true; ancestry.RouteInput(in);
    oldParent->RemoveChild(movingPanel.get()); newParent->AddChild(movingPanel,full);
    oldParent->visibility=EVisibility::Hidden; oldParent->visibility=EVisibility::Visible;
    in={}; in.cursor={20,20}; in.released[0]=true; ancestry.RouteInput(in);
    assert(capturedChild->ups==1 && oldParent->ups==0 && newParent->ups==1);

    // Traversals retain shared ownership and skip detached nodes.
    {
        FWidgetApplication deep; deep.SetViewportRect({0,0},{100,100});
        auto root=std::make_shared<UCanvasPanel>(); auto parent=root;
        constexpr int depth=300;
        for(int i=0;i<depth;++i) { auto child=std::make_shared<UCanvasPanel>(); parent->AddChild(child,full); parent=std::move(child); }
        auto leaf=std::make_shared<CaptureProbe>(); parent->AddChild(leaf,full);
        deep.AddToViewport(root); std::size_t visits=0; deep.SetContainsVisitCounterForTest(&visits);
        deep.Tick(); assert(visits < 8u*depth);
        std::size_t hoverVisits=0; deep.SetHoverVisitCounterForTest(&hoverVisits);
        FInputSnapshot stationary; stationary.cursor={10,10}; deep.RouteInput(stationary);
        hoverVisits=0; deep.RouteInput(stationary); assert(hoverVisits < 6u*depth);
        deep.SetHoverVisitCounterForTest(nullptr);
        FInputSnapshot press; press.cursor={10,10}; press.down[0]=press.pressed[0]=true; deep.RouteInput(press);
        visits=0; deep.NeedsInputRouting(); assert(visits < 3u*depth);
        std::size_t removalVisits=0; deep.SetRemovalVisitCounterForTest(&removalVisits); deep.RemoveFromViewport(root.get());
        assert(removalVisits < 3u*depth); deep.SetRemovalVisitCounterForTest(nullptr);
        deep.SetContainsVisitCounterForTest(nullptr);
    }
    FWidgetApplication mutations; mutations.SetViewportRect({0,0},{200,200});
    auto parent=std::make_shared<UCanvasPanel>(); auto first=std::make_shared<Probe>(); auto sibling=std::make_shared<Probe>();
    auto added=std::make_shared<Probe>(); parent->AddChild(first,full); parent->AddChild(sibling,full); mutations.AddToViewport(parent);
    int siblingTicks=0, addedTicks=0; sibling->onTick=[&]{++siblingTicks;}; added->onTick=[&]{++addedTicks;};
    auto* siblingRaw=sibling.get(); bool didMutate=false;
    first->onTick=[&]{ if (!didMutate) { didMutate=true; parent->RemoveChild(siblingRaw); sibling.reset(); mutations.AddToViewport(added,1); } };
    mutations.Tick(); assert(siblingTicks==0 && addedTicks==0); mutations.Tick(); assert(addedTicks==1);
    {
        FWidgetApplication wide; wide.SetViewportRect({0,0},{200,200});
        auto root=std::make_shared<UCanvasPanel>(); std::vector<std::shared_ptr<Probe>> children;
        for(int i=0;i<1000;++i) { auto child=std::make_shared<Probe>(); root->AddChild(child,full); children.push_back(child); }
        wide.AddToViewport(root);
        children.front()->onTick=[&]{ children.back()->visibility=EVisibility::Hidden; };
        int lastTicks=0; children.back()->onTick=[&]{ ++lastTicks; };
        wide.Tick(); assert(lastTicks==0 && children.front()->paints==1 && children.back()->paints==0);
        children.front()->onTick={}; children.back()->visibility=EVisibility::Visible;
        wide.Tick(); assert(lastTicks==1 && children.back()->paints==1);
        for(size_t i=0;i<children.size();++i) children[i]->onTick=[&,i] {
            auto& next=children[(i+1)%children.size()];
            next->visibility=EVisibility::Hidden; next->visibility=EVisibility::Visible;
            next->visibility=EVisibility::HitTestInvisible;
        };
        std::size_t visits=0; wide.SetContainsVisitCounterForTest(&visits);
        wide.Tick(); assert(visits<10000); wide.SetContainsVisitCounterForTest(nullptr);
    }
    FWidgetApplication removeOnRoute; removeOnRoute.SetViewportRect({0,0},{200,200});
    auto disappearingRoot=std::make_shared<UCanvasPanel>(); auto disappearingChild=std::make_shared<Probe>();
    disappearingRoot->AddChild(disappearingChild,full); removeOnRoute.AddToViewport(disappearingRoot);
    auto* rootRaw=disappearingRoot.get();
    disappearingChild->onDown=[&]{removeOnRoute.RemoveFromViewport(rootRaw); disappearingRoot.reset(); disappearingChild.reset();};
    in={}; in.cursor={10,10}; in.down[0]=in.pressed[0]=true; out=removeOnRoute.RouteInput(in); assert(out.pressed[0]);
    FWidgetApplication removeOnEnter; removeOnEnter.SetViewportRect({0,0},{200,200});
    auto enterRoot=std::make_shared<UCanvasPanel>(); auto enterChild=std::make_shared<Probe>(); enterRoot->AddChild(enterChild,full);
    removeOnEnter.AddToViewport(enterRoot); enterChild->onEnter=[&]{removeOnEnter.RemoveFromViewport(enterRoot.get());};
    removeOnEnter.RouteInput(in);
    std::cout << "WidgetCoreTest passed\n";
}
