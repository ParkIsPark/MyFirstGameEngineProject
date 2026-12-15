#include "UWorld.h"
#include "UScriptSubsystem.h"
#include "UScriptWorldSubsystem.h"
#include "UScriptComponent.h"
#include "LuaInclude.h"
#include "FLuaActorHandle.h"
#include "AActor.h"
#include "FModuleRegistrar.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
namespace fs = std::filesystem;
static std::uint64_t nestedWorldId=0;
struct StartupDestroyer : UWorldSubsystem {
    void OnWorldBeginPlay() override {
        auto& actors = GetWorld()->GetScene().Actors;
        if (!actors.empty()) GetWorld()->Destroy(actors.front());
    }
};
int main() {
    auto old = fs::current_path();
    auto root = fs::temp_directory_path() / ("script-world-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "Content/Scripts"); fs::create_directories(root / "Config");
    auto write = [&](const char* name, const char* text) { std::ofstream(root / "Content/Scripts" / name) << text; };
    write("A.lua", "global=0; return { Initialize=function(self) self.n=0; global=global+1; Engine.Log('A init '..global) end, Tick=function(self,dt) self.n=self.n+1; Engine.Log('A tick '..self.n) end, Deinitialize=function(self) Engine.Log('A end') end }");
    write("B.lua", "global=0; return { Initialize=function(self) self.n=0; global=global+1; Engine.Log('B init '..global) end, Tick=function(self,dt) self.n=self.n+1; Engine.Log('B tick '..self.n) end, Deinitialize=function(self) Engine.Log('B end') end }");
    write("InitFail.lua", "return { Initialize=function(self) error('init failure') end, Deinitialize=function(self) Engine.Log('bad end') end }");
    write("TickFail.lua", "return { Tick=function(self,dt) error('tick failure') end, Deinitialize=function(self) Engine.Log('tick end') end }");
    write("EndFail.lua", "return { Deinitialize=function(self) error('end failure') end }");
    write("Bad.lua", "return 42");
    std::ofstream(root / "Config/GameSettings.ini") << "[Render]\nShadows=0\n[ScriptSubsystems]\nScripts=Scripts/A.lua;Scripts/B.lua;Scripts/InitFail.lua;Scripts/TickFail.lua;Scripts/EndFail.lua;Scripts/Bad.lua\n";
    fs::current_path(root); std::vector<std::string> logs; int failures=0;
    auto check=[&](bool ok,const char* message) { std::cout << (ok?"PASS ":"FAIL ") << message << '\n'; failures+=!ok; };
    auto count=[&](const char* part) { return std::count_if(logs.begin(),logs.end(),[&](const auto& s) { return s.find(part)!=std::string::npos; }); };
    auto before=UScriptWorldSubsystem::LoadSettings(); std::string error;
    check(!UScriptWorldSubsystem::SaveSettings({"Scripts/B.lua"},true,error) && UScriptWorldSubsystem::LoadSettings()==before,"settings are locked during PIE");
    { UScriptSubsystem scripts([&](std::string_view s){ logs.emplace_back(s); }); scripts.SetProjectRoot(root); scripts.Init();
      { UWorld editor; editor.SetScriptSubsystem(&scripts); editor.InitializeSubsystems(EWorldKind::Editor); check(logs.empty(),"editor world excludes script subsystem"); }
      { UWorld world; world.SetScriptSubsystem(&scripts); world.InitializeSubsystems(EWorldKind::PIE); world.BeginPlay(); world.Tick(.1f); world.Tick(.2f); world.EndPlay(); world.EndPlay(); }
      check(logs.size()>2 && logs[0]=="A init 1" && logs[1]=="B init 1", "ordered initialization with isolated globals");
      check(count("A tick 1")==1 && count("A tick 2")==1 && count("B tick 1")==1 && count("B tick 2")==1,"per-script self and tick");
      check(count("Phase=Initialize") == 1 && count("Phase=Tick") == 1 && count("Phase=Deinitialize") == 1 && count("Phase=top-level") == 1,"failure phases logged once");
      check(count("bad end")==0 && count("tick end")==1 && count("A end")==1 && count("B end")==1,"failure isolation and exactly-once deinitialization");
      check(count("ScriptSubsystem Path=") >= 4,"diagnostics identify script subsystem and path");
      scripts.Shutdown(); scripts.Init(); logs.clear();
      { UWorld world; world.SetScriptSubsystem(&scripts); world.InitializeSubsystems(EWorldKind::PIE); world.BeginPlay(); world.Tick(.1f); world.EndPlay(); }
      check(count("A init 1")==1 && count("B init 1")==1 && count("A tick 1")==1,
          "VM reset recreates fresh world script instances");
      scripts.Shutdown(); }
    write("EventsWorld.lua", R"lua(
      return {
        Initialize = function(self)
          self.n = 0
          Events.On('ping', function(v, n) if v == 'bad' then error('handler boom') end end)
          Events.On('ping', function(v, n) Engine.Log('healthy ' .. v .. ':' .. n) end)
          Events.On('args', function(a, b, c) assert(a == 1 and b == nil and c == 3); Engine.Log('nil args') end)
          local removed = Events.On('ping', function() Engine.Log('removed handler') end)
          Events.Off(removed)
        end,
        OnStart = function(self) Engine.Log('world start') end,
        OnLevelLoaded = function(self) Engine.Log('level loaded') end,
        OnActorSpawned = function(self, actor) Engine.Log('spawn ' .. actor.Name) end,
        OnActorDestroyed = function(self, actor) Engine.Log('destroy ' .. actor.Name) end,
        Tick = function(self, dt) self.n = self.n + 1; Events.Emit('ping', 'tick', self.n) end,
        Deinitialize = function(self) Engine.Log('world end') end
      }
    )lua");
    write("EventsFail.lua", "return { Initialize=function(self) Events.On('ping', function() Engine.Log('failed owner leaked') end); error('expected init') end }");
    write("EventsStartFail.lua", "return { OnStart=function(self) error('start boom') end, OnActorSpawned=function(self, actor) error('spawn boom') end, OnActorDestroyed=function(self, actor) error('destroy boom') end }");
    write("EventsActor.lua", "function BeginPlay() Events.Emit('ping', 'bad', 7); Events.Emit('args', 1, nil, 3); Events.On('ping', function() Engine.Log('actor heard') end) end");
    check(UScriptWorldSubsystem::SaveSettings({"Scripts/EventsStartFail.lua","Scripts/EventsWorld.lua","Scripts/EventsFail.lua"},false,error),"event fixture settings saved");
    logs.clear();
    { UScriptSubsystem scripts([&](std::string_view s){ logs.emplace_back(s); }); scripts.SetProjectRoot(root); scripts.Init();
      { UWorld world; auto* actor = new AActor(); actor->name = "ActorOne";
        actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/EventsActor.lua"); world.Spawn(actor);
        world.SetScriptSubsystem(&scripts); world.InitializeSubsystems(EWorldKind::PIE); world.BeginPlay();
        auto* extra = new AActor(); extra->name = "ActorTwo"; world.Spawn(extra);
        world.Tick(.1f); check(world.Destroy(actor),"event actor destroyed"); world.Tick(.1f); check(world.Destroy(extra),"spawned actor destroyed"); world.EndPlay(); }
      check(count("world start")==1 && count("level loaded")==1 && count("world end")==1,"world callback lifecycle");
      check(count("Phase=OnStart")==1 && count("Phase=OnActorSpawned")==2 && count("Phase=OnActorDestroyed")==2 && count("destroy ActorTwo")==1,"world callback errors do not stop other scripts");
      check(count("spawn ActorOne")==1 && count("spawn ActorTwo")==1 && count("destroy ActorOne")==1 && count("destroy ActorTwo")==1,"spawn and destroy callbacks receive live handles");
      check(std::find(logs.begin(),logs.end(),"spawn ActorOne") < std::find(logs.begin(),logs.end(),"level loaded"), "level loaded follows loaded actor BeginPlay");
      check(count("healthy bad:7")==1 && count("healthy tick:1")==1 && count("healthy tick:2")==1,"actor events deliver ordered arguments and healthy handlers continue");
      check(count("nil args")==1,"event arguments preserve nil values");
      const auto handlerError = std::find_if(logs.begin(), logs.end(), [](const auto& s) { return s.find("Phase=Events.ping") != std::string::npos; });
      check(count("Phase=Events.ping")==1 && handlerError != logs.end() && handlerError->find("ScriptSubsystem Path=\"Content/Scripts/EventsWorld.lua\"") != std::string::npos && handlerError->find("handler boom") != std::string::npos && handlerError->find("stack traceback") != std::string::npos,"handler error isolated with owner diagnostics and traceback");
      check(count("actor heard")==1 && count("removed handler")==0 && count("failed owner leaked")==0,"off and ended or failed owner remove subscriptions");
      scripts.Shutdown(); }
    write("ScopeA.lua", "return { Initialize=function(self) Events.On('scope',function() Engine.Log('scope A') end); Events.On('co',function() Engine.Log('coroutine event') end); local own; own=Events.On('self',function() Events.Off(own); Engine.Log('self listener') end); local later; Events.On('once',function() Events.Off(later); Events.On('once',function() Engine.Log('new listener') end); Engine.Log('first listener') end); later=Events.On('once',function() Engine.Log('removed before call') end) end, Tick=function(self) Events.Emit('scope'); Events.Emit('once'); Events.Emit('self'); Events.Emit('self'); assert(coroutine.resume(coroutine.create(function() Events.Emit('co') end))) end }");
    write("ScopeB.lua", "return { Initialize=function(self) Events.On('scope',function() Engine.Log('scope B') end) end, Tick=function(self) Events.Emit('scope') end }");
    logs.clear();
    { UScriptSubsystem scripts([&](std::string_view s){ logs.emplace_back(s); }); scripts.SetProjectRoot(root); scripts.Init();
      auto a=scripts.CreateWorldScriptInstance("Content/Scripts/ScopeA.lua", 101);
      auto b=scripts.CreateWorldScriptInstance("Content/Scripts/ScopeB.lua", 102);
      check(a && b && a->BeginPlay() && b->BeginPlay() && a->Tick(.1f) && b->Tick(.1f),"world-scoped events execute");
      check(count("scope A")==1 && count("scope B")==1,"events never cross world scopes");
      check(count("first listener")==1 && count("new listener")==0 && count("removed before call")==0,"dispatch snapshots subscriptions and honors removal");
      check(a->Tick(.1f) && count("first listener")==2 && count("new listener")==1,"new listener starts on the next emission");
      check(count("coroutine event")==2,"events work on Lua coroutine threads");
      check(count("self listener")==1,"a running listener can unsubscribe itself");
      if (a) a->EndPlay(); if (b) b->EndPlay(); a.reset(); b.reset();
      logs.clear();
      auto c=scripts.CreateWorldScriptInstance("Content/Scripts/ScopeA.lua", 77);
      auto d=scripts.CreateWorldScriptInstance("Content/Scripts/ScopeB.lua", 77);
      check(c && d && c->BeginPlay() && d->BeginPlay(),"same-world subscribers initialize");
      d->EndPlay();
      check(c->Tick(.1f) && count("scope A")==1 && count("scope B")==0,"ended script listeners are removed before instance destruction");
      c->EndPlay(); c.reset(); d.reset();
      auto stale=scripts.CreateWorldScriptInstance("Content/Scripts/ScopeA.lua", 88);
      check(stale && stale->BeginPlay(),"VM reset fixture subscribes");
      scripts.Shutdown(); check(stale && !stale->Tick(.1f),"VM reset invalidates subscribed script safely"); stale.reset();
      scripts.Init(); logs.clear(); auto fresh=scripts.CreateWorldScriptInstance("Content/Scripts/ScopeA.lua", 88);
      check(fresh && fresh->BeginPlay() && fresh->Tick(.1f) && count("scope A")==1,"VM reset removes old event subscriptions");
      if (fresh) fresh->EndPlay(); fresh.reset(); scripts.Shutdown(); }
    write("StopStart.lua", "return { OnStart=function(self) Engine.Log('request stop') end, Deinitialize=function(self) Engine.Log('stop deinit') end }");
    check(UScriptWorldSubsystem::SaveSettings({"Scripts/StopStart.lua"},false,error),"reentrant stop fixture saved");
    logs.clear();
    { UWorld* current = nullptr; UScriptSubsystem scripts([&](std::string_view s){ logs.emplace_back(s); if (s == "request stop" && current) current->EndPlay(); });
      scripts.SetProjectRoot(root); scripts.Init(); UWorld world; current = &world; world.SetScriptSubsystem(&scripts);
      world.BeginPlay(); check(count("request stop")==1 && count("stop deinit")==1 && !world.GetSubsystem<UScriptWorldSubsystem>(),"stop requested in OnStart is deferred until callbacks return");
      current = nullptr; scripts.Shutdown(); }
    write("StopDestroy.lua", "return { OnActorDestroyed=function(self, actor) Engine.Log('stop on destroy') end, Deinitialize=function(self) Engine.Log('destroy deinit') end }");
    check(UScriptWorldSubsystem::SaveSettings({"Scripts/StopDestroy.lua"},false,error),"destroy stop fixture saved");
    logs.clear();
    { UWorld* current = nullptr; UScriptSubsystem scripts([&](std::string_view s){ logs.emplace_back(s); if (s == "stop on destroy" && current) current->EndPlay(); });
      scripts.SetProjectRoot(root); scripts.Init(); UWorld world; current = &world; auto* actor = new AActor(); world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay();
      check(world.Destroy(actor) && count("stop on destroy")==1 && count("destroy deinit")==1 && !world.GetSubsystem<UScriptWorldSubsystem>(),"stop requested in OnActorDestroyed waits for dispatch and deletion");
      current = nullptr; scripts.Shutdown(); }
    write("StartupDestroyed.lua", "return { OnActorDestroyed=function(self, actor) Engine.Log('startup destroy '..actor.Name) end, OnActorSpawned=function(self, actor) Engine.Log('unexpected spawn') end }");
    check(UScriptWorldSubsystem::SaveSettings({"Scripts/StartupDestroyed.lua"},false,error),"startup destruction fixture saved");
    logs.clear();
    { int owner; FModuleRegistrar registrar(&owner); registrar.RegisterWorldSubsystem<StartupDestroyer>("StartupDestroyer");
      UScriptSubsystem scripts([&](std::string_view s){ logs.emplace_back(s); }); scripts.SetProjectRoot(root); scripts.Init();
      { UWorld world; auto* actor = new AActor(); actor->name = "Unstarted"; world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay();
        check(world.GetScene().Actors.empty() && count("startup destroy Unstarted")==1 && count("unexpected spawn")==0,"destroyed loaded actor emits callback before its BeginPlay"); world.EndPlay(); }
      scripts.Shutdown(); registrar.UnregisterAll(); }
    write("TimerSurvives.lua", "return { Initialize=function(self) Timer.After(.1,function() Engine.Log('world timer survived') end) end, Tick=function(self) error('world tick failed') end }");
    check(UScriptWorldSubsystem::SaveSettings({"Scripts/TimerSurvives.lua"},false,error),"world timer fixture saved"); logs.clear();
    { UScriptSubsystem scripts([&](std::string_view s){ logs.emplace_back(s); }); scripts.SetProjectRoot(root); scripts.Init();
      { UWorld world; world.SetScriptSubsystem(&scripts); world.BeginPlay(); world.Tick(.05f); world.Tick(.1f); world.EndPlay(); }
      check(count("world timer survived")==1 && count("world tick failed")==1,"world timer continues after Tick failure"); scripts.Shutdown(); }
    write("DeferredStopWorld.lua", "return { OnActorSpawned=function(self, actor) if actor.Name=='' then Engine.Log('stop during deferred spawn') end end, Deinitialize=function(self) Engine.Log('deferred stop deinit') end }");
    write("DeferredSpawnTwo.lua", "local done=false; return { Tick=function(self) if not done then done=true; World.Spawn('Actor'); World.Spawn('Actor') end end }");
    check(UScriptWorldSubsystem::SaveSettings({"Scripts/DeferredStopWorld.lua"},false,error),"deferred stop fixture saved");
    logs.clear();
    { UWorld* current=nullptr; UScriptSubsystem scripts([&](std::string_view s){ logs.emplace_back(s); if (s=="stop during deferred spawn" && current) current->EndPlay(); });
      scripts.SetProjectRoot(root); scripts.Init(); UWorld world; current=&world;
      auto* actor=new AActor(); actor->name="driver"; actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/DeferredSpawnTwo.lua");
      world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay(); world.Tick(.01f);
      check(count("stop during deferred spawn")==1 && count("deferred stop deinit")==1 && world.GetScene().Actors.size()==2 && !world.GetSubsystem<UScriptWorldSubsystem>(),"stop during deferred spawn cancels the remaining queued actors");
      current=nullptr; scripts.Shutdown(); }
    write("NestedWorld.lua", "return { OnActorDestroyed=function(self, actor) assert(coroutine.running()); Engine.Log('nested callback '..actor.Name) end }");
    write("NestedActor.lua", "return { Tick=function(self) if not self.done then self.done=true; NestedDestroy() end end }");
    check(UScriptWorldSubsystem::SaveSettings({"Scripts/NestedWorld.lua"},false,error),"nested callback fixture saved"); logs.clear();
    { UScriptSubsystem scripts([&](std::string_view s){logs.emplace_back(s);});
      scripts.Bindings().Register("NestedDestroy",[](lua_State* L){ lua_pushcfunction(L,[](lua_State*)->int { auto* world=FindLuaWorld(nestedWorldId); if(world && world->GetScene().Actors.size()>1) world->Destroy(world->GetScene().Actors.back()); return 0; }); lua_setglobal(L,"NestedDestroy"); });
      scripts.SetProjectRoot(root); scripts.Init(); { UWorld world; nestedWorldId=world.RenderHistoryId; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/NestedActor.lua"); world.Spawn(actor); auto* target=new AActor(); target->name="nested target"; world.Spawn(target); world.SetScriptSubsystem(&scripts); world.BeginPlay(); world.Tick(.01f); check(count("nested callback nested target")==1,"nested coroutine callback executes during Lua resume"); world.EndPlay(); } scripts.Shutdown(); nestedWorldId=0; }
    write("RecoverWorld.lua", "return { Initialize=function() error('bad world startup') end }");
    check(UScriptWorldSubsystem::SaveSettings({"Scripts/RecoverWorld.lua"},false,error),"world reload fixture saved"); logs.clear();
    { UScriptSubsystem scripts([&](std::string_view s){logs.emplace_back(s);}); scripts.SetProjectRoot(root); scripts.Init();
      { UWorld world; world.SetScriptSubsystem(&scripts); world.InitializeSubsystems(EWorldKind::PIE); world.BeginPlay();
        write("NestedWorld.lua", "return { OnActorDestroyed=function(self, actor) assert(coroutine.running()); Engine.Log('nested callback '..actor.Name) end }");
    write("NestedActor.lua", "return { Tick=function(self) if not self.done then self.done=true; NestedDestroy() end end }");
    check(UScriptWorldSubsystem::SaveSettings({"Scripts/NestedWorld.lua"},false,error),"nested callback fixture saved"); logs.clear();
    { UScriptSubsystem scripts([&](std::string_view s){logs.emplace_back(s);});
      scripts.Bindings().Register("NestedDestroy",[](lua_State* L){ lua_pushcfunction(L,[](lua_State*)->int { auto* world=FindLuaWorld(nestedWorldId); if(world && world->GetScene().Actors.size()>1) world->Destroy(world->GetScene().Actors.back()); return 0; }); lua_setglobal(L,"NestedDestroy"); });
      scripts.SetProjectRoot(root); scripts.Init(); { UWorld world; nestedWorldId=world.RenderHistoryId; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/NestedActor.lua"); world.Spawn(actor); auto* target=new AActor(); target->name="nested target"; world.Spawn(target); world.SetScriptSubsystem(&scripts); world.BeginPlay(); world.Tick(.01f); check(count("nested callback nested target")==1,"nested coroutine callback executes during Lua resume"); world.EndPlay(); } scripts.Shutdown(); nestedWorldId=0; }
    write("RecoverWorld.lua", "return { Initialize=function() Engine.Log('world recovered startup') end, Tick=function() Engine.Log('world recovered tick') end }");
        world.Tick(.3f); check(count("world recovered startup")==1 && count("world recovered tick")==1,"world script retries failed startup after edit");
        write("NestedWorld.lua", "return { OnActorDestroyed=function(self, actor) assert(coroutine.running()); Engine.Log('nested callback '..actor.Name) end }");
    write("NestedActor.lua", "return { Tick=function(self) if not self.done then self.done=true; NestedDestroy() end end }");
    check(UScriptWorldSubsystem::SaveSettings({"Scripts/NestedWorld.lua"},false,error),"nested callback fixture saved"); logs.clear();
    { UScriptSubsystem scripts([&](std::string_view s){logs.emplace_back(s);});
      scripts.Bindings().Register("NestedDestroy",[](lua_State* L){ lua_pushcfunction(L,[](lua_State*)->int { auto* world=FindLuaWorld(nestedWorldId); if(world && world->GetScene().Actors.size()>1) world->Destroy(world->GetScene().Actors.back()); return 0; }); lua_setglobal(L,"NestedDestroy"); });
      scripts.SetProjectRoot(root); scripts.Init(); { UWorld world; nestedWorldId=world.RenderHistoryId; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/NestedActor.lua"); world.Spawn(actor); auto* target=new AActor(); target->name="nested target"; world.Spawn(target); world.SetScriptSubsystem(&scripts); world.BeginPlay(); world.Tick(.01f); check(count("nested callback nested target")==1,"nested coroutine callback executes during Lua resume"); world.EndPlay(); } scripts.Shutdown(); nestedWorldId=0; }
    write("RecoverWorld.lua", "return { Initialize=function() error('bad world reload again') end }"); world.Tick(.3f);
        write("NestedWorld.lua", "return { OnActorDestroyed=function(self, actor) assert(coroutine.running()); Engine.Log('nested callback '..actor.Name) end }");
    write("NestedActor.lua", "return { Tick=function(self) if not self.done then self.done=true; NestedDestroy() end end }");
    check(UScriptWorldSubsystem::SaveSettings({"Scripts/NestedWorld.lua"},false,error),"nested callback fixture saved"); logs.clear();
    { UScriptSubsystem scripts([&](std::string_view s){logs.emplace_back(s);});
      scripts.Bindings().Register("NestedDestroy",[](lua_State* L){ lua_pushcfunction(L,[](lua_State*)->int { auto* world=FindLuaWorld(nestedWorldId); if(world && world->GetScene().Actors.size()>1) world->Destroy(world->GetScene().Actors.back()); return 0; }); lua_setglobal(L,"NestedDestroy"); });
      scripts.SetProjectRoot(root); scripts.Init(); { UWorld world; nestedWorldId=world.RenderHistoryId; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/NestedActor.lua"); world.Spawn(actor); auto* target=new AActor(); target->name="nested target"; world.Spawn(target); world.SetScriptSubsystem(&scripts); world.BeginPlay(); world.Tick(.01f); check(count("nested callback nested target")==1,"nested coroutine callback executes during Lua resume"); world.EndPlay(); } scripts.Shutdown(); nestedWorldId=0; }
    write("RecoverWorld.lua", "return { Initialize=function() Engine.Log('world recovered again') end, Tick=function() Engine.Log('world second tick') end }"); world.Tick(.3f);
        check(count("world recovered again")==1 && count("world second tick")==1,"world script retries failed reload after edit"); world.EndPlay(); } scripts.Shutdown(); }
    bool saved=UScriptWorldSubsystem::SaveSettings({"Scripts/B.lua","Scripts/A.lua"},false,error);
    if (!saved) std::cout << "Save error: " << error << '\n';
    auto reloaded=UScriptWorldSubsystem::LoadSettings();
    if (reloaded != std::vector<std::string>({"Scripts/B.lua","Scripts/A.lua"})) for (const auto& path : reloaded) std::cout << "Reloaded: " << path << '\n';
    check(saved && reloaded==std::vector<std::string>({"Scripts/B.lua","Scripts/A.lua"}),"save and reload reordered list");
    std::ifstream settings(root / "Config/GameSettings.ini"); std::string content((std::istreambuf_iterator<char>(settings)),{}); settings.close();
    check(content.find("Shadows=0")!=std::string::npos,"unrelated settings preserved");
    std::string normalized; check(!UScriptWorldSubsystem::NormalizeEntry("Scripts/../evil.lua",normalized,error) && !UScriptWorldSubsystem::NormalizeEntry("Scripts/x.txt",normalized,error),"unsafe and non-Lua entries rejected");
    fs::current_path(old); fs::remove_all(root); return failures ? 1 : 0;
}
