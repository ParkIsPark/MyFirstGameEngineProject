#include "../FLuaActorHandle.h"
#include "../LuaInclude.h"
#include "../FLuaScriptInstance.h"
#include "../../World/UWorld.h"
#include "../../Render/RenderingThread.h"
#include "../../UI/FWidgetApplication.h"
#include "../../UI/UCanvasPanel.h"
#include "../../UI/UTextBlock.h"
#include "../../UI/UButton.h"
#include "../../UI/UProgressBar.h"
#include "../../UI/UImage.h"
#include <cmath>
#include <cstring>
#include <cstdio>
#include <stdexcept>
#include <unordered_map>

namespace {
constexpr const char* WidgetMeta="Engine.WidgetHandle";
struct WidgetHandle { std::uint64_t owner, widget; };
struct LuaCanvas : UCanvasPanel { bool IsHitTestable() const override { return false; } };
struct Node { std::shared_ptr<UWidget> widget; int callback=LUA_NOREF; };
struct Owner {
    std::uint64_t world; lua_State* state; lua_State* registry;
    std::filesystem::path rootPath; std::string context; std::function<void(std::string_view)> sink;
    std::shared_ptr<UCanvasPanel> canvas; std::shared_ptr<FWidgetFontAtlas> font;
    std::unordered_map<std::uint64_t,Node> widgets; std::uint64_t next=1;
};
std::unordered_map<std::uint64_t,Owner>& Owners() { static auto* owners=new std::unordered_map<std::uint64_t,Owner>; return *owners; }
template<int (*Fn)(lua_State*)> int Protected(lua_State* state) {
    char error[1024]={}; try { return Fn(state); }
    catch (const std::exception& e) { std::snprintf(error,sizeof(error),"%s",e.what()); }
    catch (...) { std::snprintf(error,sizeof(error),"unknown UI error"); }
    return luaL_error(state,"%s",error);
}
Owner& GetOwner(std::uint64_t id) {
    if (!IsInGameThread()) throw std::runtime_error("UI requires the game thread");
    auto it=Owners().find(id); if (it==Owners().end() || !FindLuaWorld(it->second.world)) throw std::runtime_error("script UI has ended"); return it->second;
}
WidgetHandle Handle(lua_State* state) {
    auto* h=static_cast<WidgetHandle*>(luaL_testudata(state,1,WidgetMeta)); if (!h) throw std::runtime_error("invalid widget handle"); return *h;
}
Node& GetNode(WidgetHandle h) {
    auto& owner=GetOwner(h.owner); auto it=owner.widgets.find(h.widget); if(it==owner.widgets.end()) throw std::runtime_error("widget has ended"); return it->second;
}
int Traceback(lua_State* state) { const char* message=lua_type(state,1)==LUA_TSTRING?lua_tostring(state,1):"non-string Lua error"; luaL_traceback(state,state,message,1); return 1; }
void Click(std::uint64_t id,std::uint64_t widget) noexcept {
    try {
        auto& owner=GetOwner(id); auto it=owner.widgets.find(widget); if(it==owner.widgets.end() || it->second.callback==LUA_NOREF) return;
        lua_State* state=owner.state; auto sink=owner.sink; auto context=owner.context; const int reference=it->second.callback;
        const int top=lua_gettop(state); if(!lua_checkstack(state,3)) { sink(context+" Phase=UI.OnClicked: cannot grow Lua stack"); return; }
        lua_pushcfunction(state,Traceback); const int handler=lua_gettop(state); lua_rawgeti(state,LUA_REGISTRYINDEX,reference);
        FLuaExecutionScope execution(id);
        if(lua_pcall(state,0,0,handler)!=LUA_OK) { const char* error=lua_type(state,-1)==LUA_TSTRING?lua_tostring(state,-1):"non-string Lua error"; try { sink(context+" Phase=UI.OnClicked: "+error); } catch (...) {} }
        lua_settop(state,top);
    } catch (...) { /* isolate callbacks from input routing */ }
}
float Field(lua_State* state,int index,const char* name,float fallback) {
    if (!lua_istable(state,index)) return fallback;
    lua_getfield(state,index,name); const float value=lua_isnil(state,-1)?fallback:static_cast<float>(luaL_checknumber(state,-1)); lua_pop(state,1);
    if(!std::isfinite(value)) throw std::runtime_error("UI geometry must be finite"); return value;
}
int SetText(lua_State* state) {
    auto& node=GetNode(Handle(state)); const char* text=luaL_checkstring(state,2);
    if(auto* label=dynamic_cast<UTextBlock*>(node.widget.get())) label->text=text;
    else if(auto* button=dynamic_cast<UButton*>(node.widget.get())) { auto* label=dynamic_cast<UTextBlock*>(button->Children().at(0).get()); label->text=text; }
    else throw std::runtime_error("widget has no text"); return 0;
}
int SetPercent(lua_State* state) { auto& node=GetNode(Handle(state)); auto* bar=dynamic_cast<UProgressBar*>(node.widget.get()); if(!bar) throw std::runtime_error("widget is not a progress bar"); float value=static_cast<float>(luaL_checknumber(state,2)); if(!std::isfinite(value)) throw std::runtime_error("invalid percent"); bar->percent=glm::clamp(value,0.f,1.f); return 0; }
int SetVisible(lua_State* state) { auto& node=GetNode(Handle(state)); if(lua_type(state,2)!=LUA_TBOOLEAN) throw std::runtime_error("expected boolean"); node.widget->visibility=lua_toboolean(state,2)?(dynamic_cast<UButton*>(node.widget.get())?EVisibility::Visible:EVisibility::HitTestInvisible):EVisibility::Hidden; return 0; }
int OnClicked(lua_State* state) { auto h=Handle(state); auto& owner=GetOwner(h.owner); auto& node=GetNode(h); if(!dynamic_cast<UButton*>(node.widget.get()) || !lua_isfunction(state,2)) throw std::runtime_error("OnClicked expects a button and function"); lua_pushvalue(state,2); int ref=luaL_ref(state,LUA_REGISTRYINDEX); luaL_unref(owner.registry,LUA_REGISTRYINDEX,node.callback); node.callback=ref; return 0; }
int Index(lua_State* state) {
    GetNode(Handle(state)); const char* key=luaL_checkstring(state,2);
    if(!std::strcmp(key,"SetText")) lua_pushcfunction(state,Protected<SetText>);
    else if(!std::strcmp(key,"SetPercent")) lua_pushcfunction(state,Protected<SetPercent>);
    else if(!std::strcmp(key,"SetVisible")) lua_pushcfunction(state,Protected<SetVisible>);
    else if(!std::strcmp(key,"OnClicked")) lua_pushcfunction(state,Protected<OnClicked>); else lua_pushnil(state); return 1;
}
int Add(lua_State* state) {
    const auto id=static_cast<std::uint64_t>(lua_tointeger(state,lua_upvalueindex(1)));
    const int kind=static_cast<int>(lua_tointeger(state,lua_upvalueindex(2)));
    const char* initial=kind==2?nullptr:luaL_checkstring(state,1);
    const float percent=kind==2?static_cast<float>(luaL_optnumber(state,1,1)):1.f;
    FCanvasSlot slot; slot.anchors.min=slot.anchors.max={Field(state,2,"anchorX",0),Field(state,2,"anchorY",0)};
    slot.offsets={Field(state,2,"x",0),Field(state,2,"y",0),Field(state,2,"width",200),Field(state,2,"height",30)};
    auto& owner=GetOwner(id); auto* world=FindLuaWorld(owner.world); if(!world || !world->WidgetApp()) throw std::runtime_error("UI viewport unavailable");
    if(!std::isfinite(percent)) throw std::runtime_error("invalid percent");
    std::uint64_t widgetId;
    {
        if(!owner.canvas) { owner.canvas=std::make_shared<LuaCanvas>(); owner.font=std::make_shared<FWidgetFontAtlas>(); owner.font->AddFont("Content/Engine/Fonts/Inter-Regular.ttf"); world->WidgetApp()->AddToViewport(owner.canvas); }
        std::shared_ptr<UWidget> widget;
        if(kind==0) { auto label=std::make_shared<UTextBlock>(); label->text=initial; label->font=owner.font; label->visibility=EVisibility::HitTestInvisible; widget=label; }
        else if(kind==1) { auto button=std::make_shared<UButton>(); auto label=std::make_shared<UTextBlock>(); label->text=initial; label->font=owner.font; label->visibility=EVisibility::HitTestInvisible; button->AddChild(label); widget=button; }
        else if(kind==2) { auto bar=std::make_shared<UProgressBar>(); bar->percent=glm::clamp(percent,0.f,1.f); bar->visibility=EVisibility::HitTestInvisible; widget=bar; }
        else { std::filesystem::path relative=std::filesystem::u8path(initial); if(relative.has_root_path()) throw std::runtime_error("image path must be beneath Content"); for(const auto& part:relative) if(part=="..") throw std::runtime_error("image path traversal forbidden"); if(relative.empty() || *relative.begin()!="Content") relative=std::filesystem::path("Content")/relative; const auto content=std::filesystem::canonical(owner.rootPath/"Content"), target=std::filesystem::canonical(owner.rootPath/relative); auto c=content.begin(), t=target.begin(); for(;c!=content.end();++c,++t) if(t==target.end() || *c!=*t) throw std::runtime_error("image path escapes Content"); auto image=std::make_shared<UImage>(); image->path=target.generic_u8string(); image->visibility=EVisibility::HitTestInvisible; widget=image; }
        widgetId=owner.next++; owner.widgets.emplace(widgetId,Node{widget,LUA_NOREF});
        if(auto* button=dynamic_cast<UButton*>(widget.get())) button->OnClicked=[id,widgetId] { Click(id,widgetId); };
        if(!owner.canvas->AddChild(widget,slot)) { owner.widgets.erase(widgetId); throw std::runtime_error("cannot attach widget"); }
    }
    auto* h=static_cast<WidgetHandle*>(lua_newuserdatauv(state,sizeof(WidgetHandle),0)); *h={id,widgetId}; luaL_getmetatable(state,WidgetMeta); lua_setmetatable(state,-2); return 1;
}
}
namespace {
int InstallUIMetatable(lua_State* state) {
    luaL_newmetatable(state,WidgetMeta); lua_pushcfunction(state,Protected<Index>); lua_setfield(state,-2,"__index"); lua_pushboolean(state,0); lua_setfield(state,-2,"__metatable"); lua_pop(state,1); return 0;
}
}
void PrepareLuaUIBindings(lua_State* state) {
    if(!state) return; lua_pushcfunction(state,InstallUIMetatable);
    if(lua_pcall(state,0,0,0)!=LUA_OK) { lua_pop(state,1); throw std::runtime_error("cannot install Lua UI metatable"); }
}
void PushLuaUIBindings(lua_State* state,lua_State* registry,std::uint64_t world,std::uint64_t id,const std::filesystem::path& root,const std::string& context,const std::function<void(std::string_view)>& sink) {
    Owners().emplace(id,Owner{world,state,registry,root,context,sink});
    InstallUIMetatable(state);
    const int environment=lua_absindex(state,-1); lua_newtable(state);
    const char* names[]={"AddText","AddButton","AddProgress","AddImage"};
    for(int kind=0;kind!=4;++kind) { lua_pushinteger(state,static_cast<lua_Integer>(id)); lua_pushinteger(state,kind); lua_pushcclosure(state,Protected<Add>,2); lua_setfield(state,-2,names[kind]); }
    lua_setfield(state,environment,"UI");
}
void RemoveLuaUIBindings(std::uint64_t id) noexcept {
    auto it=Owners().find(id); if(it==Owners().end()) return;
    auto& owner=it->second;
    for(auto& node:owner.widgets) luaL_unref(owner.registry,LUA_REGISTRYINDEX,node.second.callback);
    if(auto* world=FindLuaWorld(owner.world); world && world->WidgetApp() && owner.canvas) world->WidgetApp()->RemoveFromViewport(owner.canvas.get());
    Owners().erase(it);
}
