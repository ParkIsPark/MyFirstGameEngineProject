// Recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name LuaBindingTest
// Prerequisite: Engine.sln Debug|Win32. Deliberately outside Test.vcxproj.
#include "UScriptSubsystem.h"
#include "LuaInclude.h"
#include "FLuaSol.h"
#include "FLuaActorHandle.h"
#include "UWorld.h"
#include "AActor.h"
#include "UScriptComponent.h"
#include "UMeshComponent.h"
#include "PointLightComponent.h"
#include "UBoxComponent.h"
#include "USphereComponent.h"
#include "FArchive.h"
#include "UAudioSubsystem.h"
#include "FWidgetApplication.h"
#include "UImage.h"
#include "Engine.h"
#include "FWorldSerializer.h"
#include "FModuleRegistrar.h"
#include <GLFW/glfw3.h>
#include "../Engine/Core/Reflection/ReflectMacros.h"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <objbase.h>
#include <winioctl.h>
#include <aclapi.h>
#pragma comment(lib, "advapi32.lib")
#include <algorithm>
#include <vector>

static bool CreateLevelJunction(const std::filesystem::path& target,const std::filesystem::path& link) {
    namespace fs=std::filesystem; fs::create_directory(link);
    HANDLE handle=CreateFileW(link.c_str(),GENERIC_WRITE,0,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
    if(handle==INVALID_HANDLE_VALUE) return false;
    const auto printable=fs::path(target).make_preferred().native(); const auto substitute=L"\\??\\"+printable;
    struct Junction { DWORD tag; WORD length,reserved,substituteOffset,substituteLength,printOffset,printLength; wchar_t buffer[4096]; } data{};
    assert(substitute.size()+printable.size()+2<4096); data.tag=IO_REPARSE_TAG_MOUNT_POINT;
    data.substituteLength=WORD(substitute.size()*sizeof(wchar_t)); data.printOffset=data.substituteLength+sizeof(wchar_t);
    data.printLength=WORD(printable.size()*sizeof(wchar_t)); data.length=8+data.printOffset+data.printLength+sizeof(wchar_t);
    std::copy(substitute.begin(),substitute.end(),data.buffer); std::copy(printable.begin(),printable.end(),data.buffer+substitute.size()+1);
    DWORD returned=0; const bool ok=DeviceIoControl(handle,FSCTL_SET_REPARSE_POINT,&data,data.length+8,nullptr,0,&returned,nullptr)!=0; CloseHandle(handle); return ok;
}

struct LuaFixtureActor : AActor {
    float Speed = 3.f;
    int Count = 2; int Secret = 5; bool Active = false; glm::vec3 Axis{1,0,0}; glm::vec4 Tint{1,1,1,1}; std::string Label = "before";
    const char* TypeName() const override { return "LuaFixtureActor"; }
    static FClassInfo* StaticClassInfo();
};
struct FAudioSubsystemTestAccess { static void FailVoice(UAudioSubsystem& audio,long result) { audio.HandleVoiceCreationFailure(result); } };
struct FInputStateTestAccess {
    static FInputState PressSpace() { FInputState input; input.keys_[GLFW_KEY_SPACE] = true; input.pressed_[GLFW_KEY_SPACE] = true; input.buttons_[0] = true; input.mousePressed_[0] = true; input.mouseX_ = 12; input.mouseY_ = 34; return input; }
    static FInputState HoldSpace() { FInputState input; input.keys_[GLFW_KEY_SPACE] = true; return input; }
    static FInputState HoldW() { FInputState input; input.keys_[GLFW_KEY_W] = true; return input; }
};
struct TestLevelEngine : Engine {
    void Prepare(const std::filesystem::path& root, const char* script=nullptr, FLuaLogSink sink={}) {
        auto* scripts=subsystems_.Get<UScriptSubsystem>(); scripts->SetProjectRoot(root); scripts->Init();
        if(sink) scripts->SetLogSink(std::move(sink));
        world_=new UWorld(); world_->SetScriptSubsystem(scripts); auto* actor=new AActor(); actor->name="old"; if(script) actor->AddComponent<UScriptComponent>().SetScriptPath(script); world_->Spawn(actor); world_->BeginPlay(); AttachRenderScene(world_);
    }
    UWorld* Current() const { return world_; }
    UScriptSubsystem* Scripts() { return subsystems_.Get<UScriptSubsystem>(); }
    void Apply() { ProcessRequestedLevel(); }
};
struct LevelReadFailure : UActorComponent {
    std::string_view TypeName() const override { return "LevelReadFailure"; }
    void Serialize(FArchive& archive) override { if(archive.IsLoading()) throw std::runtime_error("level read fixture"); UActorComponent::Serialize(archive); }
};
struct LevelProxyFailure : UPrimitiveComponent {
    std::string_view TypeName() const override { return "LevelProxyFailure"; }
    FPrimitiveSceneProxy* CreateSceneProxy() override { throw std::runtime_error("level proxy fixture"); }
};
REFLECT_BEGIN(LuaFixtureActor, AActor, "LuaFixtureActor")
 PROP(Speed, PF_Editable | PF_Saved | PF_Script) PROP(Count, PF_Saved | PF_Script) PROP(Secret, PF_Saved) PROP(Active, PF_Saved | PF_Script)
 PROP(Axis, PF_Saved | PF_Script) PROP(Tint, PF_Saved | PF_Script) PROP(Label, PF_Saved | PF_Script)
REFLECT_END()

int main(int argc, char** argv)
{
    namespace fs = std::filesystem;
    if (argc == 5 && std::string(argv[1]) == "save-worker") {
        std::vector<std::string> logs;
        const auto base=fs::u8path(argv[4]).wstring();
        HANDLE ready=OpenEventW(EVENT_MODIFY_STATE,FALSE,(base+L"-ready-"+fs::u8path(argv[3]).wstring()).c_str());
        HANDLE start=OpenEventW(SYNCHRONIZE,FALSE,(base+L"-start").c_str());
        if(!ready || !start) { std::cerr << "worker event open error " << GetLastError() << '\n'; return 10; }
        SetEvent(ready); CloseHandle(ready); const auto wait=WaitForSingleObject(start,30000); CloseHandle(start);
        if(wait!=WAIT_OBJECT_0) { std::cerr << "worker start wait " << wait << " error " << GetLastError() << '\n'; return 11; }
        UScriptSubsystem worker([&](std::string_view s) { logs.emplace_back(s); });
        worker.SetProjectRoot(fs::path(argv[2])); worker.Init();
        UWorld world; auto* actor=new AActor();
        actor->AddComponent<UScriptComponent>().SetScriptPath(std::string("Content/Scripts/Worker") + argv[3] + ".lua");
        world.Spawn(actor); world.SetScriptSubsystem(&worker); world.BeginPlay(); world.EndPlay();
        std::ofstream diagnostic(fs::path(argv[2])/"Saved"/(std::string("worker-")+argv[3]+".log"));
        for(const auto& item:logs) diagnostic << item << '\n';
        return logs.size()==1 && logs[0]=="worker done" ? 0 : 1;
    }
    const auto root = fs::temp_directory_path() / ("lua-core-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "Content/Scripts");
    const char* checks = R"lua(
        assert(io == nil and os == nil and package == nil)
        assert(ExtensionValue() == 42)
        local a, b = Vec3(1, 2, 3), Vec3(4, 5, 6)
        assert(getmetatable(a) == false and getmetatable(Time) == false)
        assert(Vec3.__gc==nil and Color.__gc==nil and Quat.__gc==nil)
        for _,v in ipairs({a, Color(1,1,1,1), Quat.FromEuler(Vec3(0,0,0)), Time}) do
          assert(getmetatable(v)==false and v.__gc==nil and v.__close==nil and v.__index==nil, tostring(v).." gc="..tostring(v.__gc).." close="..tostring(v.__close).." index="..tostring(v.__index))
          assert(not pcall(function() v.__gc(v) end))
        end
        assert(not pcall(a.Dot, Color(1,1,1,1), a))
        local safeq=Quat.FromEuler(Vec3(0,0,0))
        assert(not pcall(safeq.Rotate, Color(1,1,1,1), a))
        assert(not pcall(safeq.Rotate, safeq, Time))
        assert(not pcall(function() return a+Color(1,1,1,1) end))
        assert(not pcall(function() Time.Delta = 1 end))
        assert(not pcall(function() Time.unexpected = 1 end))
        assert(a + b == Vec3(5, 7, 9) and b - a == Vec3(3, 3, 3))
        assert(a * 2 == Vec3(2, 4, 6) and 2 * a == a * 2 and a / 2 == Vec3(.5, 1, 1.5))
        assert(a:Dot(b) == 32 and a:Cross(b) == Vec3(-3, 6, -3))
        assert(Vec3(3, 4, 0):Length() == 5 and Vec3(0, 0, 0):Normalize() == Vec3(0, 0, 0))
        assert(math.abs(Vec3(3, 4, 0):Normalize():Length() - 1) < 0.0001)
        a.x = 7; a.y = 8; a.z = 9; assert(a.x == 7 and a.y == 8 and a.z == 9)
        assert(tostring(a):find('Vec3', 1, true))
        assert(not pcall(function() return a / 0 end))
        local q = Quat.FromEuler(Vec3(0, 0, 90))
        local v = (q * Quat.FromEuler(Vec3(0, 0, 0))):Rotate(Vec3(1, 0, 0))
        assert(math.abs(v.x) < .0001 and math.abs(v.y - 1) < .0001)
        local c = Color(.1, .2, .3, 1); c.r = .5; c.g = .6; c.b = .7; c.a = .8
        assert(math.abs(c.r-.5) < .0001 and math.abs(c.g-.6) < .0001 and math.abs(c.b-.7) < .0001 and math.abs(c.a-.8) < .0001)
        assert(math.abs(Time.Delta - .25) < .0001 and math.abs(Time.Now - .5) < .0001)
        Log.Info('hello'); Log.Warn('caution'); Log.Error('problem'); Engine.Log('legacy')
    )lua";
    std::vector<std::string> logs;
    UScriptSubsystem scripts([&](std::string_view s) { logs.emplace_back(s); });
    scripts.Bindings().Register("TestExtension", [](lua_State* state) {
        sol::state_view lua(state);
        lua.set_function("ExtensionValue", [] { return 42; });
        lua_newtable(state); lua_newtable(state); lua_pushinteger(state,42); lua_setfield(state,-2,"value"); lua_setfield(state,-2,"inner"); lua_setglobal(state,"TestNested");
        lua_pushcfunction(state, [](lua_State* s) { lua_pushvalue(s, 1); lua_setglobal(s, "heldActor"); lua_pushvalue(s, 2); lua_setglobal(s, "heldTransform"); lua_pushvalue(s, 3); lua_setglobal(s, "heldComponent"); return 0; });
        lua_setglobal(state, "HoldHandles");
        lua_pushcfunction(state, [](lua_State* s) { lua_pushvalue(s, 1); lua_setglobal(s, "heldInput"); return 0; });
        lua_setglobal(state, "HoldInput");
        lua_pushcfunction(state, [](lua_State* s) { lua_pushvalue(s, 1); lua_setglobal(s, "heldAudio"); return 0; });
        lua_setglobal(state, "HoldAudio");
        lua_pushcfunction(state, [](lua_State* s) { lua_pushvalue(s,1); lua_setglobal(s,"sharedKey"); return 0; }); lua_setglobal(state,"HoldKey");
        lua_pushcfunction(state, [](lua_State* s) { lua_getglobal(s,"sharedKey"); lua_pushboolean(s,lua_rawequal(s,1,-1)); return 1; }); lua_setglobal(state,"SameKey");
        lua_pushcfunction(state, [](lua_State* s) { lua_pushvalue(s, 1); lua_setglobal(s, "heldUI"); return 0; }); lua_setglobal(state, "HoldUI");
        const auto key = sol::usertype_traits<glm::vec3>::gc_table();
        lua_pushlstring(state, key.data(), key.size()); lua_setglobal(state, "StorageKey");
        lua_pushlstring(state, key.data(), key.size());
        lua_pushcclosure(state, [](lua_State* s) { lua_getglobal(s, lua_tostring(s, lua_upvalueindex(1))); return 1; }, 1);
        lua_setglobal(state, "GetVec3Storage");
        lua_newuserdatauv(state, 1, 0); lua_setglobal(state, "UntrustedRaw");
        lua_pushinteger(state, 1); lua_setglobal(state, "sol.testscalar");
        lua_newtable(state); lua_setglobal(state, "sol.testtable");
    });
    scripts.SetProjectRoot(root); scripts.Init(); assert(scripts.State());
    scripts.AdvanceTime(.25f); scripts.AdvanceTime(.25f);
    lua_State* state = scripts.State();
    if (luaL_dostring(state, checks) != LUA_OK) { std::cerr << lua_tostring(state, -1) << '\n'; return 1; }
    { std::ofstream file(root / "Content/Scripts/Core.lua"); file << "function BeginPlay()\n" << checks << "\nend\n"; }
    auto instance = scripts.CreateScriptInstance("Content/Scripts/Core.lua", "test");
    assert(instance && instance->BeginPlay());
    assert(logs.size() == 8 && logs[0] == "Info: hello" && logs[1] == "Warn: caution" && logs[2] == "Error: problem" && logs[3] == "legacy");
    instance.reset();
    { std::ofstream file(root / "Content/Scripts/Security.lua"); file << R"lua(
      assert(_G[StorageKey] == nil and UntrustedRaw == nil and _G['sol.testscalar'] == nil and _G['sol.testtable'] == nil)
      local storage=GetVec3Storage(); assert(storage ~= nil and getmetatable(storage) == false)
      assert(not pcall(function() getmetatable(storage).__gc(storage) end)); assert(Vec3(1,2,3).x == 1 and Time.Now >= 0)
    )lua"; }
    { auto safe=scripts.CreateScriptInstance("Content/Scripts/Security.lua", "sandbox"); assert(safe); }
    { auto* actor=new AActor(); RegisterLuaActor(*actor); PushLuaActorHandle(state, MakeLuaActorHandle(*actor)); lua_setglobal(state, "backstopActor");
      delete actor; if (luaL_dostring(state, "assert(not backstopActor:IsValid())") != LUA_OK) { std::cerr << lua_tostring(state,-1) << '\n'; return 1; } }
    { std::ofstream file(root / "Content/Scripts/Clock.lua");
      file << "function Tick(dt) assert(math.abs(Time.Delta-dt)<.0001 and math.abs(Time.Now-.25)<.0001); Engine.Log('world time') end"; }
    { UWorld world; auto* actor = new AActor();
      actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Clock.lua");
      world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay(); world.Tick(.25f); world.EndPlay(); }
    assert(logs.size() == 9 && logs.back() == "world time");
    int reflectionOwner;
    assert(RegisterClassInfo(LuaFixtureActor::StaticClassInfo(), &reflectionOwner));
    { std::ofstream file(root / "Content/Scripts/Actor.lua"); file << R"lua(
      local script = {}
      function script:BeginPlay()
        assert(self.Actor:IsValid() and self.Actor.Name == 'Fixture')
        local t = self.Actor.Transform
        t.Location = Vec3(1,2,3); t.Rotation = Vec3(0,10,0); t.Scale = Vec3(2,2,2)
        assert(t.Location == Vec3(1,2,3) and t.Rotation == Vec3(0,10,0) and t.Scale == Vec3(2,2,2))
        assert(self.Actor:Get('Speed') == 3); self.Actor:Set('Speed', 8)
        self.Actor:Set('Count', 18/2); self.Actor:Set('Active', true); self.Actor:Set('Axis', Vec3(0,1,0))
        self.Actor:Set('Tint', Color(.2,.3,.4,1)); self.Actor:Set('Label', 'after')
        assert(self.Actor:Get('Count') == 9 and self.Actor:Get('Active') and self.Actor:Get('Axis') == Vec3(0,1,0))
        assert(math.abs(self.Actor:Get('Tint').r - .2) < .0001 and self.Actor:Get('Label') == 'after')
        assert(not pcall(function() self.Actor:Set('Count', 'bad') end))
        assert(not pcall(function() self.Actor:Set('Count', 1.5) end) and not pcall(function() self.Actor:Set('Secret', 0) end))
        assert(not pcall(function() self.Actor:Get('Unknown') end))
        local light = self.Actor:GetComponent('PointLight'); local mesh = self.Actor:GetComponent('Mesh')
        light.Intensity = 5; light.Color = Color(.5,.6,.7,1); light.AttenuationRadius = 42
        assert(light.Intensity == 5 and light.AttenuationRadius == 42)
        mesh.Visible = false; assert(not mesh.Visible); mesh.Visible = true; assert(mesh.Visible)
        HoldHandles(self.Actor, t, light)
      end
      function script:Tick(dt) self.Actor.Transform.Rotation = self.Actor.Transform.Rotation + Vec3(0,dt*10,0) end
      return script
    )lua"; }
    { UWorld world; auto* actor = new LuaFixtureActor(); actor->name = "Fixture";
      actor->SetMesh(new UMeshComponent()); actor->AddComponent<PointLightComponent>();
      actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Actor.lua");
      world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay(); world.Tick(.5f);
      assert(actor->Speed == 8.f && actor->GetActorRotation().y == 15.f);
      assert(actor->Count == 9 && actor->Active && actor->Axis == glm::vec3(0,1,0) && actor->Label == "after");
      assert(world.Destroy(actor));
      const char* stale = "assert(not heldActor:IsValid()); for _,fn in ipairs({function() return heldActor.Name end, function() return heldTransform.Location end, function() return heldComponent.Intensity end}) do local ok,err=pcall(fn); assert(not ok and err:find('destroyed actor',1,true)) end";
      if (luaL_dostring(state, stale) != LUA_OK) { std::cerr << lua_tostring(state, -1) << '\n'; return 1; }
      world.EndPlay(); }
    { std::ofstream file(root / "Content/Scripts/Lifetime.lua"); file << "return { BeginPlay = function(self) HoldHandles(self.Actor, self.Actor.Transform, self.Actor:GetComponent('Mesh')) end, EndPlay = function(self) assert(self.Actor:IsValid()); Engine.Log('valid end') end }"; }
    { UWorld world; auto* actor = new AActor(); actor->SetMesh(new UMeshComponent());
      actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Lifetime.lua");
      world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay();
      actor->SetMesh(new UMeshComponent());
      const char* replaced = "assert(heldActor:IsValid()); local ok,err=pcall(function() return heldComponent.Visible end); assert(not ok and err:find('destroyed component',1,true))";
      if (luaL_dostring(state, replaced) != LUA_OK) { std::cerr << lua_tostring(state, -1) << '\n'; return 1; }
      world.EndPlay();
      assert(logs.back() == "valid end");
      if (luaL_dostring(state, "oldActor = heldActor; assert(not oldActor:IsValid())") != LUA_OK) { std::cerr << lua_tostring(state, -1) << '\n'; return 1; }
      world.BeginPlay();
      if (luaL_dostring(state, "assert(heldActor:IsValid() and not oldActor:IsValid())") != LUA_OK) { std::cerr << lua_tostring(state, -1) << '\n'; return 1; }
      world.EndPlay(); }
    { std::ofstream file(root / "Content/Scripts/LegacyTable.lua"); file << "function BeginPlay() assert(self.Actor:IsValid()); Engine.Log('legacy table callback') end; return { unrelated=true }"; }
    { UWorld world; auto* actor = new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/LegacyTable.lua"); world.Spawn(actor);
      const auto start=logs.size(); world.SetScriptSubsystem(&scripts); world.BeginPlay(); assert(logs.size()==start+1 && logs.back()=="legacy table callback"); world.EndPlay(); }
    { std::ofstream file(root / "Content/Scripts/Parented.lua"); file << "return { BeginPlay = function(self) self.Actor.Transform.Location = Vec3(1,2,3); assert(self.Actor.Transform.Location == Vec3(1,2,3)) end }"; }
    { UWorld world; auto* parent = new AActor(); auto* child = new AActor();
      parent->SetActorLocation(glm::vec3(5,0,0)); child->RootComponent->AttachTo(parent->RootComponent);
      child->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Parented.lua");
      world.Spawn(parent); world.Spawn(child); world.SetScriptSubsystem(&scripts); world.BeginPlay();
      assert(child->GetActorLocation() == glm::vec3(1,2,3)); world.EndPlay(); }
    { std::ofstream file(root / "Content/Scripts/Force.lua"); file << "return { BeginPlay = function(self) self.Actor:AddForce(Vec3(2,3,4)); self.Actor:SetVelocity(Vec3(5,6,7)); HoldHandles(self.Actor, self.Actor.Transform, self.Actor:GetComponent('Mesh')) end }"; }
    { UWorld world; auto* actor = new AActor(); actor->SetPhysics(new UBoxComponent());
      actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Force.lua");
      world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay();
      assert(actor->physics->force == glm::vec3(2,3,4) && actor->physics->velocity == glm::vec3(5,6,7));
      actor->physics->bSimulate = false;
      if (luaL_dostring(state, "assert(not pcall(function() heldActor:AddForce(Vec3(1,0,0)) end)); assert(not pcall(function() heldActor:SetVelocity(Vec3(1,0,0)) end))") != LUA_OK) { std::cerr << lua_tostring(state, -1) << '\n'; return 1; }
      world.Destroy(actor);
      if (luaL_dostring(state, "assert(not pcall(function() heldActor:AddForce(Vec3(1,0,0)) end))") != LUA_OK) { std::cerr << lua_tostring(state, -1) << '\n'; return 1; }
      world.EndPlay(); }
    FActorFactory::Register("LuaSpawnFixture", []() -> AActor* { auto* a = new AActor(); a->name = "spawned"; return a; });
    {
      fs::create_directories(root / "Content/Scripts/Samples");
      fs::copy_file("Content/Scripts/Samples/Spinner.lua", root / "Content/Scripts/Samples/Spinner.lua");
      FWidgetApplication app; UWorld world; auto* actor = new AActor();
      auto& light = actor->AddComponent<PointLightComponent>();
      auto& script = actor->AddComponent<UScriptComponent>(); script.SetScriptPath("Content/Scripts/Samples/Spinner.lua");
      world.Spawn(actor); world.SetWidgetApp(&app); world.SetScriptSubsystem(&scripts); world.BeginPlay();
      world.SetInput(FInputStateTestAccess::PressSpace()); world.Tick(.01f);
      assert(world.GetScene().Actors.size() == 2 && light.LightIntensity.x == 5.f);
      world.SetInput(FInputStateTestAccess::HoldSpace());
      for (int i=0; i<4; ++i) world.Tick(.1f);
      world.Tick(.09f); assert(world.GetScene().Actors.size() == 7 && light.LightIntensity.x == 5.f);
      world.SetInput(FInputState{}); world.Tick(.02f); assert(light.LightIntensity.x == 1.f);
      world.EndPlay();
      std::cout << "Spinner held input and half-second flash: PASS\n";
    }
    { std::ofstream file(root / "Content/Scripts/World.lua"); file << R"lua(
      local spawned, following
      return { Tick = function(self, dt)
        if not spawned then
          assert(Input.IsKeyDown(Key.Space) and Input.WasPressed(Key.Space)); HoldInput(Input.IsKeyDown)
          assert(Input.IsMouseDown(0) and Input.WasMousePressed(0))
          local p=Input.MousePosition(); assert(p.x==12 and p.y==34)
          Camera.SetLocation(Vec3(0,0,5)); Camera.LookAt(Vec3(0,0,0)); Camera.SetRotation(Vec3(0,0,0))
          spawned=World.Spawn('LuaSpawnFixture', {Location=Vec3(3,2,1)})
          assert(not spawned:IsValid() and World.Find('spawned')==nil)
        elseif not following then
          assert(not Input.IsKeyDown(Key.Space) and not Input.WasPressed(Key.Space))
          assert(spawned.Transform.Location==Vec3(3,2,1)); assert(World.Find('spawned').Name=='spawned')
          assert(#World.FindAll('Actor')==2); Camera.Follow(spawned, Vec3(1,0,0)); following=true
        else
          spawned:Destroy()
          assert(spawned:IsValid() and World.Find('spawned') ~= nil)
          Engine.Log('world services passed'); spawned = false
        end
      end }
    )lua"; }
    { UWorld world; auto* actor = new AActor(); actor->name = "driver";
      actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/World.lua"); world.Spawn(actor);
      world.SetScriptSubsystem(&scripts); world.SetInput(FInputStateTestAccess::PressSpace()); world.BeginPlay();
      world.Tick(.01f); assert(world.GetScene().Actors.size()==2);
      auto filtered = FInputStateTestAccess::PressSpace(); filtered.ClearKeyboard(); world.SetInput(filtered);
      world.Tick(.01f); assert(world.GetScene().Actors.size()==2 && world.GetCamera().eye == glm::vec3(4,2,1));
      world.Tick(.01f); assert(world.GetScene().Actors.size()==1 && logs.back()=="world services passed");
      world.EndPlay();
      if (luaL_dostring(state, "assert(not pcall(heldInput, 32))") != LUA_OK) { std::cerr << lua_tostring(state, -1) << '\n'; return 1; }
      world.BeginPlay();
      if (luaL_dostring(state, "assert(not pcall(heldInput, 32))") != LUA_OK) { std::cerr << lua_tostring(state, -1) << '\n'; return 1; }
      world.EndPlay(); }
    { std::ofstream file(root / "Content/Scripts/Wait.lua"); file << R"lua(
      local ok,err = pcall(Wait, 1); assert(not ok and err:find('coroutine%-capable'))
      return { BeginPlay = function(self)
        Events.On('no-yield', function() local ok,err=pcall(Wait, 0); assert(not ok and err:find('coroutine%-capable')) end)
        Events.Emit('no-yield')
        Timer.After(.1, function() Wait(.1); Engine.Log('timer finished') end)
        Wait(.2); Engine.Log('wait finished')
      end }
    )lua"; }
    { UWorld world; auto* a = new AActor();
      a->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Wait.lua");
      world.Spawn(a); world.SetScriptSubsystem(&scripts); world.BeginPlay();
      const auto start = logs.size(); world.Tick(.1f); assert(logs.size() == start);
      world.Tick(.1f); assert(logs.size() == start + 2 && logs[start] == "timer finished" && logs[start+1] == "wait finished");
      world.EndPlay(); }
    { UWorld world; auto* a = new AActor();
      a->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Wait.lua");
      world.Spawn(a); world.SetScriptSubsystem(&scripts); world.BeginPlay();
      const auto start = logs.size(); world.Tick(.05f); assert(world.Destroy(a)); world.Tick(1.f); assert(logs.size() == start);
      world.EndPlay(); }
    { UWorld world; auto* a = new AActor();
      a->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Wait.lua");
      world.Spawn(a); world.SetScriptSubsystem(&scripts); world.BeginPlay();
      const auto start = logs.size(); world.Tick(.05f); world.EndPlay(); world.BeginPlay();
      world.Tick(.05f); assert(logs.size() == start); world.EndPlay(); }
    { std::ofstream f(root / "Content/Scripts/ManagedProducer.lua"); f << "return { Tick=function(self) if not self.sent then self.sent=true; local closer <close> = setmetatable({}, {__close=function() local ok=pcall(Timer.After,0,function() Engine.Log('unexpected late timer') end); assert(not ok); Engine.Log('close guarded') end}); Events.Emit('managed-thread',coroutine.running()); Wait(100) end end }"; }
    { std::ofstream f(root / "Content/Scripts/ManagedConsumer.lua"); f << "local held; return { BeginPlay=function() Events.On('managed-thread',function(t) held=t end) end, Tick=function() if held then local ok=coroutine.resume(held); assert(not ok); Engine.Log('managed resume rejected') end end }"; }
    { UWorld world; auto* a=new AActor(); auto* b=new AActor(); a->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/ManagedProducer.lua"); b->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/ManagedConsumer.lua"); world.Spawn(a); world.Spawn(b); world.SetScriptSubsystem(&scripts); world.BeginPlay(); const auto start=logs.size(); world.Tick(.01f); assert(world.Destroy(a)); world.Tick(.01f); assert(logs.size()==start+3 && logs[start]=="managed resume rejected" && logs[start+1]=="close guarded" && logs.back()=="managed resume rejected"); world.EndPlay(); }
    { std::ofstream file(root / "Content/Scripts/Raycast.lua"); file << R"lua(
      return { BeginPlay = function(self)
        assert(Physics.Raycast(Vec3(0,0,0), Vec3(2,0,0), 10).Actor.Name=='source')
        local hit=Physics.Raycast(Vec3(0,0,0), Vec3(2,0,0), 10, {Ignore=self.Actor})
        assert(hit and hit.Actor.Name=='target' and math.abs(hit.Distance-4.5)<.001)
        assert(hit.Location==Vec3(4.5,0,0) and hit.Normal==Vec3(-1,0,0))
        assert(Physics.Raycast(Vec3(0,0,0), Vec3(-1,0,0), 10, {Ignore=self.Actor})==nil)
        local sphere=Physics.Raycast(Vec3(0,2,0), Vec3(1,0,0), 10)
        assert(sphere and sphere.Actor.Name=='sphere' and math.abs(sphere.Distance-4.5)<.001 and sphere.Normal==Vec3(-1,0,0))
        assert(not pcall(Physics.Raycast, Vec3(0,0,0), Vec3(0,0,0), 10))
        Engine.Log('raycast passed')
      end }
    )lua"; }
    { UWorld world; auto* target = new AActor(); target->name = "target"; target->SetPhysics(new UBoxComponent());
      target->physics->bSimulate = false; target->SetActorLocation(glm::vec3(5,0,0)); world.Spawn(target);
      auto* sphere = new AActor(); sphere->name="sphere"; sphere->SetPhysics(new USphereComponent()); sphere->physics->bSimulate=false; sphere->SetActorLocation(glm::vec3(5,2,0)); world.Spawn(sphere);
      auto* source = new AActor(); source->name="source"; source->SetPhysics(new UBoxComponent()); source->physics->bSimulate=false; source->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Raycast.lua"); world.Spawn(source);
      const auto start = logs.size(); world.SetScriptSubsystem(&scripts); world.BeginPlay();
      assert(logs.size()==start+1 && logs.back()=="raycast passed"); world.EndPlay(); }
    { std::ofstream file(root / "Content/Scripts/Hit.lua"); file << R"lua(
      return { OnHit = function(self, other)
        assert(other.Name=='wall' and self.Actor:IsValid()); self.Actor:Destroy(); assert(self.Actor:IsValid())
        Engine.Log('hit passed')
      end }
    )lua"; }
    { std::ofstream file(root / "Content/Scripts/HitOther.lua"); file << "return { OnHit = function(self, other) assert(other.Name == 'moving'); Engine.Log('other hit') end }"; }
    { UWorld world; auto* wall = new AActor(); wall->name="wall"; wall->SetPhysics(new UBoxComponent()); wall->physics->bSimulate=false;
      wall->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/HitOther.lua"); world.Spawn(wall);
      auto* moving = new AActor(); moving->name="moving"; moving->SetPhysics(new UBoxComponent()); moving->physics->bAffectedByGravity=false; moving->SetActorLocation(glm::vec3(.75f,0,0));
      moving->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Hit.lua"); world.Spawn(moving);
      const auto start = logs.size(); world.SetScriptSubsystem(&scripts); world.BeginPlay(); world.Tick(.01f);
      assert(logs.size()==start+2 && logs[start]=="other hit" && logs.back()=="hit passed" && world.GetScene().Actors.size()==1); world.EndPlay(); }
    fs::create_directories(root / "Content/Audio");
    { std::ofstream wav(root / "Content/Audio/silence.wav", std::ios::binary);
      const auto u16 = [&](unsigned n) { wav.put(static_cast<char>(n)); wav.put(static_cast<char>(n>>8)); };
      const auto u32 = [&](unsigned n) { u16(n); u16(n>>16); };
      wav.write("RIFF",4); u32(36+32000); wav.write("WAVEfmt ",8); u32(16); u16(1); u16(1); u32(8000); u32(16000); u16(2); u16(16);
      wav.write("data",4); u32(32000); for (int i=0;i<32000;++i) wav.put(0); }
    { std::ofstream bad(root / "Content/Audio/bad.wav", std::ios::binary); bad << "invalid wave"; }
    { std::ofstream wav(root / "Content/Audio/extended.wav", std::ios::binary);
      const auto u16=[&](unsigned n){wav.put(static_cast<char>(n));wav.put(static_cast<char>(n>>8));}; const auto u32=[&](unsigned n){u16(n);u16(n>>16);};
      wav.write("RIFF",4); u32(4+8+40+8+2+8+1); wav.write("WAVEfmt ",8); u32(40); u16(0xfffe); u16(1); u32(8000); u32(16000); u16(2); u16(16); u16(22); u16(16); u32(0); u32(1); u16(0); u16(0x10); const unsigned char guid[]={0x80,0,0,0xaa,0,0x38,0x9b,0x71}; wav.write(reinterpret_cast<const char*>(guid),8); wav.write("data",4); u32(2); u16(0); wav.write("JUNK",4); u32(1); wav.put(0); }
    { UAudioSubsystem audio; audio.SetProjectRoot(root); audio.SetHeadless(true); audio.Init(); const auto one=audio.Play("Audio/extended.wav",1.f,1); const auto two=audio.Play("Audio/extended.wav",1.f,1); audio.Stop(one); audio.Stop(two); audio.Shutdown(); }
    { std::ofstream file(root / "Content/Scripts/Audio.lua"); file << R"lua(
      return { BeginPlay = function(self)
        local sound=Audio.Play('Audio/silence.wav', .5); sound:SetVolume(.2); HoldAudio(sound); sound:Stop(); sound:Stop()
        assert(not pcall(Audio.Play, '../outside.wav'))
        assert(not pcall(Audio.Play, 'Audio/bad.wav'))
        assert(not pcall(Audio.Play, 'Audio/silence.wav', -1))
        Engine.Log('audio passed')
      end }
    )lua"; }
    { UAudioSubsystem audio; audio.SetProjectRoot(root); audio.Init();
      UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Audio.lua"); world.Spawn(actor);
      world.SetAudioSubsystem(&audio); world.SetScriptSubsystem(&scripts); const auto start=logs.size(); world.BeginPlay();
      assert(logs.size()==start+1 && logs.back()=="audio passed"); world.EndPlay();
      if (luaL_dostring(state, "assert(not pcall(function() heldAudio:Stop() end))") != LUA_OK) { std::cerr << lua_tostring(state,-1) << '\n'; return 1; }
      audio.Shutdown(); }
    { UAudioSubsystem audio; audio.SetProjectRoot(root); audio.SetHeadless(true); audio.Init(); assert(!audio.HasDevice());
      const auto sound=audio.Play("Audio/silence.wav", 1.f, 1); audio.SetVolume(sound,.5f); audio.Stop(sound); audio.StopWorld(1); audio.Shutdown(); const auto stopped=audio.Play("Audio/missing.wav",1.f,1); audio.Stop(stopped); assert(!audio.HasDevice()); }
    { std::ofstream wav(root / "Content/Audio/short.wav", std::ios::binary);
      const auto u16=[&](unsigned n){wav.put(static_cast<char>(n));wav.put(static_cast<char>(n>>8));}; const auto u32=[&](unsigned n){u16(n);u16(n>>16);};
      wav.write("RIFF",4); u32(36+320); wav.write("WAVEfmt ",8); u32(16); u16(1); u16(1); u32(8000); u32(16000); u16(2); u16(16); wav.write("data",4); u32(320); for(int i=0;i<320;++i) wav.put(0); }
    { UAudioSubsystem audio; audio.SetProjectRoot(root); audio.Init(); APTTYPE apartment; APTTYPEQUALIFIER qualifier;
      assert(SUCCEEDED(CoGetApartmentType(&apartment,&qualifier)) && (apartment==APTTYPE_STA || apartment==APTTYPE_MAINSTA)); audio.Play("Audio/short.wav",1.f,1);
      if(audio.HasDevice()) { assert(audio.ActiveVoiceCount()==1); for(int i=0;i<150 && audio.ActiveVoiceCount();++i) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); audio.Tick(.02f); } assert(audio.ActiveVoiceCount()==0); }
      const bool hadDevice=audio.HasDevice(); bool rejected=false; try { FAudioSubsystemTestAccess::FailVoice(audio,static_cast<long>(0x8007000eu)); } catch(const std::runtime_error&) { rejected=true; }
      assert(rejected && audio.HasDevice()==hadDevice); if(hadDevice) { audio.Play("Audio/short.wav",1.f,1); assert(audio.HasDevice()); }
      FAudioSubsystemTestAccess::FailVoice(audio,static_cast<long>(0x88960004u)); assert(!audio.HasDevice()); audio.Play("Audio/short.wav",1.f,1); assert(!audio.HasDevice()); audio.Shutdown(); }
    { std::ofstream image(root / "Content/ui.ppm",std::ios::binary); image << "P6\n1 1\n255\n"; image.put(0); image.put(0); image.put(0); }
    {
      const auto project=root/"ImageProject", outside=root/"ImageOutside"; fs::create_directory(project); fs::create_directory(outside);
      std::ofstream(outside/"ui.ppm",std::ios::binary) << "P6\n1 1\n255\nabc";
      assert(CreateLevelJunction(outside,project/"Content")); bool rejected=false;
      try { UImage image; image.SetContainedSource(fs::canonical(project),"ui.ppm"); } catch(const std::exception&) { rejected=true; }
      assert(rejected && RemoveDirectoryW((project/"Content").c_str()));
    }
    {
      { std::ofstream image(root/"Content/stable.ppm",std::ios::binary); image << "P6\n1 1\n255\n"; image.put(17); image.put(34); image.put(51); }
      std::ofstream(root/"Content/Scripts/StableImage.lua") << "return {BeginPlay=function() UI.AddImage('stable.ppm',{width=20,height=20}) end}";
      FWidgetApplication app; app.SetViewportRect({0,0},{100,100}); UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/StableImage.lua"); world.Spawn(actor); world.SetWidgetApp(&app); world.SetScriptSubsystem(&scripts); world.BeginPlay();
      { std::ofstream image(root/"Content/stable.ppm",std::ios::binary|std::ios::trunc); image << "P6\n1 1\n255\n"; image.put(90); image.put(91); image.put(92); }
      app.Tick(); const auto draw=app.TakeDrawList(); assert(draw && !draw->textures.empty());
      bool found=false; for(const auto& entry:draw->textures) if(entry.second->pixels.size()==4 && entry.second->pixels[0]==17 && entry.second->pixels[1]==34 && entry.second->pixels[2]==51) found=true;
      assert(found); world.EndPlay();
    }
    { std::ofstream file(root / "Content/Scripts/UI.lua"); file << R"lua(
      return { BeginPlay=function(self)
        local label=UI.AddText('old',{x=0,y=100,width=100,height=20}); label:SetText('counter 1'); HoldUI(label)
        local bar=UI.AddProgress(.2,{x=0,y=130,width=100,height=20}); bar:SetPercent(.6)
        local image=UI.AddImage('ui.ppm',{x=0,y=160,width=20,height=20}); image:SetVisible(false)
        assert(not pcall(UI.AddImage,'../outside.ppm'))
        local bad=UI.AddButton('bad',{x=0,y=0,width=80,height=30}); bad:OnClicked(function() error('button boom') end)
        local good=UI.AddButton('good',{x=100,y=0,width=80,height=30}); good:OnClicked(function() Engine.Log('button healthy') end)
      end }
    )lua"; }
    { FWidgetApplication app; app.SetViewportRect({0,0},{300,240}); UWorld world; auto* actor=new AActor();
      actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/UI.lua"); world.Spawn(actor);
      world.SetWidgetApp(&app); world.SetScriptSubsystem(&scripts); const auto start=logs.size(); world.BeginPlay(); app.Tick();
      const auto click=[&](float x) { FInputSnapshot in; in.cursor={x,10}; in.pressed[0]=in.down[0]=true; app.RouteInput(in); in={}; in.cursor={x,10}; in.released[0]=true; app.RouteInput(in); };
      click(10); click(110);
      assert(logs.size()==start+2 && logs[start].find("Phase=UI.OnClicked")!=std::string::npos && logs[start].find("button boom")!=std::string::npos && logs[start].find("stack traceback")!=std::string::npos && logs.back()=="button healthy");
      assert(world.Destroy(actor)); assert(!app.HasRoots()); world.EndPlay();
      if (luaL_dostring(state,"assert(not pcall(function() heldUI:SetText('stale') end))")!=LUA_OK) { std::cerr << lua_tostring(state,-1) << '\n'; return 1; } }
    { FWidgetApplication app; app.SetViewportRect({0,0},{300,240}); UWorld world; auto* actor=new AActor();
      actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/UI.lua"); world.Spawn(actor);
      world.SetWidgetApp(&app); world.SetScriptSubsystem(&scripts); world.BeginPlay(); assert(app.HasRoots()); world.EndPlay(); assert(!app.HasRoots()); }
    { std::ofstream file(root / "Content/Scripts/UISecond.lua"); file << "return { BeginPlay=function(self) local b=UI.AddButton('second',{x=200,y=0,width=80,height=30}); b:OnClicked(function() Engine.Log('second owner') end) end }"; }
    { FWidgetApplication app; app.SetViewportRect({0,0},{300,240}); UWorld world; auto* first=new AActor(); auto* second=new AActor();
      first->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/UI.lua"); second->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/UISecond.lua"); world.Spawn(first); world.Spawn(second);
      world.SetWidgetApp(&app); world.SetScriptSubsystem(&scripts); world.BeginPlay(); app.Tick(); const auto start=logs.size();
      const auto click=[&](float x) { FInputSnapshot in; in.cursor={x,10}; in.pressed[0]=in.down[0]=true; app.RouteInput(in); in={}; in.cursor={x,10}; in.released[0]=true; app.RouteInput(in); };
      click(110); click(210); assert(logs.size()==start+2 && logs[start]=="button healthy" && logs.back()=="second owner");
      assert(world.Destroy(first) && app.HasRoots()); assert(world.Destroy(second) && !app.HasRoots()); world.EndPlay(); }
    { UWorld target; auto* actor=new AActor(); actor->name="next level actor"; target.Spawn(actor);
      std::ofstream file(root / "Content/Next.world"); file << FWorldSerializer::Save(target); }
    { std::ofstream file(root / "Content/Scripts/Game.lua"); file << R"lua(
      return { BeginPlay=function(self)
        assert(Save.Get('missing')==nil); Save.Set('score',42.5); Save.Set('name','line\nvalue'); Save.Set('enabled',true)
        assert(Save.Get('score')==42.5 and Save.Get('name')=='line\nvalue' and Save.Get('enabled')==true)
        assert(not pcall(Save.Set,'bad',{}) and not pcall(Game.LoadLevel,'../escape.world'))
        Game.LoadLevel('Content/Next.world'); assert(self.Actor:IsValid()); Engine.Log('level queued')
      end }
    )lua"; }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Game.lua"); world.Spawn(actor);
      world.SetScriptSubsystem(&scripts); const auto start=logs.size(); world.BeginPlay();
      assert(logs.size()==start+1 && logs.back()=="level queued" && world.GetScene().Actors.size()==1);
      assert(world.TakeLuaLevel()==fs::canonical(root / "Content/Next.world")); world.EndPlay(); }
    { std::ofstream file(root / "Content/Scripts/SaveReload.lua"); file << "return { BeginPlay=function() assert(Save.Get('score')==42.5 and Save.Get('name')=='line\\nvalue' and Save.Get('enabled')); Engine.Log('save reload') end }"; }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/SaveReload.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); const auto start=logs.size(); world.BeginPlay(); assert(logs.size()==start+1 && logs.back()=="save reload"); world.EndPlay(); }
    {
        const auto readonlyRoot=root/"ReadOnlyProject"; fs::create_directories(readonlyRoot/"Content/Scripts");
        std::ofstream(readonlyRoot/"Content/Scripts/ReadOnly.lua") << "return {BeginPlay=function() assert(Save.Get('missing')==nil); Engine.Log('readonly save read') end}";
        HANDLE token=nullptr; assert(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)); DWORD bytes=0; GetTokenInformation(token,TokenUser,nullptr,0,&bytes);
        std::vector<unsigned char> tokenInfo(bytes); assert(GetTokenInformation(token,TokenUser,tokenInfo.data(),bytes,&bytes)); CloseHandle(token);
        auto* user=reinterpret_cast<TOKEN_USER*>(tokenInfo.data()); PACL oldAcl=nullptr,newAcl=nullptr; PSECURITY_DESCRIPTOR descriptor=nullptr;
        auto path=readonlyRoot.wstring(); assert(GetNamedSecurityInfoW(path.data(),SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,nullptr,nullptr,&oldAcl,nullptr,&descriptor)==ERROR_SUCCESS);
        EXPLICIT_ACCESSW entry{}; entry.grfAccessPermissions=FILE_ADD_SUBDIRECTORY; entry.grfAccessMode=DENY_ACCESS; entry.grfInheritance=NO_INHERITANCE;
        entry.Trustee.TrusteeForm=TRUSTEE_IS_SID; entry.Trustee.TrusteeType=TRUSTEE_IS_USER; entry.Trustee.ptstrName=reinterpret_cast<LPWSTR>(user->User.Sid);
        assert(SetEntriesInAclW(1,&entry,oldAcl,&newAcl)==ERROR_SUCCESS); assert(SetNamedSecurityInfoW(path.data(),SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,nullptr,nullptr,newAcl,nullptr)==ERROR_SUCCESS);
        const bool denied=!CreateDirectoryW((readonlyRoot/"Saved").c_str(),nullptr) && GetLastError()==ERROR_ACCESS_DENIED;
        std::vector<std::string> observed;
        { UScriptSubsystem reader([&](std::string_view s){observed.emplace_back(s);}); reader.SetProjectRoot(readonlyRoot); reader.Init(); UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/ReadOnly.lua"); world.Spawn(actor); world.SetScriptSubsystem(&reader); world.BeginPlay(); world.EndPlay(); reader.Shutdown(); }
        const bool noDirectory=!fs::exists(readonlyRoot/"Saved");
        const auto restored=SetNamedSecurityInfoW(path.data(),SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,nullptr,nullptr,oldAcl,nullptr); LocalFree(newAcl); LocalFree(descriptor);
        assert(restored==ERROR_SUCCESS && denied && noDirectory && observed.size()==1 && observed[0]=="readonly save read");
    }
    { std::ofstream f(root / "Content/Scripts/SaveLimits.lua"); f << R"lua(
      return { BeginPlay=function() Save.Clear(); Save.Set('integer',42); assert(math.type(Save.Get('integer'))=='integer')
        local v=string.rep('x',4096); local failed=false
        for i=1,100 do if not pcall(Save.Set,'slot'..i,v) then failed=true; break end end
        assert(failed and Save.Get('integer')==42); Save.Delete('integer'); assert(Save.Get('integer')==nil); Save.Clear(); assert(Save.Get('slot1')==nil); Engine.Log('save limits passed')
      end }
    )lua"; }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/SaveLimits.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); const auto start=logs.size(); world.BeginPlay(); assert(logs.size()==start+1 && logs.back()=="save limits passed"); world.EndPlay(); }
    { std::ofstream f(root / "Saved/LuaSave.dat",std::ios::binary); f << "LuaSave1\n676f6f64\ti\t7\nnot-a-valid-line\n626164\tn\tnot-a-number\n"; }
    { std::ofstream f(root / "Content/Scripts/SaveCorrupt.lua"); f << "return { BeginPlay=function() assert(Save.Get('good')==7 and Save.Get('bad')==nil); Save.Set('new',true); assert(Save.Get('good')==7); Engine.Log('save recovery passed') end }"; }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/SaveCorrupt.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); const auto start=logs.size(); world.BeginPlay(); assert(logs.size()==start+1 && logs.back()=="save recovery passed"); world.EndPlay(); }
    {
        for (int i=0;i<2;++i) {
            std::ofstream f(root / ("Content/Scripts/Worker"+std::to_string(i)+".lua"));
            f << "return { BeginPlay=function() for n=1,50 do Save.Set('worker" << i << "-'..n,n) end Engine.Log('worker done') end }";
        }
        { std::ofstream f(root/"Content/Scripts/Worker2.lua"); f << "return {BeginPlay=function() for n=1,400 do local a=Save.Get('worker0-1'); local b=Save.Get('worker1-1'); assert(a==nil or a==1); assert(b==nil or b==1) end Engine.Log('worker done') end}"; }
        wchar_t exe[MAX_PATH]; assert(GetModuleFileNameW(nullptr,exe,MAX_PATH));
        const auto base=L"Local\\GoldfishSave-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
        HANDLE startEvent=CreateEventW(nullptr,TRUE,FALSE,(base+L"-start").c_str()); assert(startEvent);
        HANDLE ready[3]{}; PROCESS_INFORMATION children[3]{};
        for (int i=0;i<3;++i) {
            ready[i]=CreateEventW(nullptr,TRUE,FALSE,(base+L"-ready-"+std::to_wstring(i)).c_str()); assert(ready[i]);
            std::wstring command=L"\""+std::wstring(exe)+L"\" save-worker \""+root.wstring()+L"\" "+std::to_wstring(i)+L" \""+base+L"\"";
            STARTUPINFOW startup{}; startup.cb=sizeof(startup);
            assert(CreateProcessW(nullptr,command.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&startup,&children[i]));
        }
        const auto readyResult=WaitForMultipleObjects(3,ready,TRUE,30000); if(readyResult!=WAIT_OBJECT_0) std::cerr << "save workers not ready: " << readyResult << " error " << GetLastError() << '\n'; assert(readyResult==WAIT_OBJECT_0);
        SetEvent(startEvent); CloseHandle(startEvent); for(auto event:ready) CloseHandle(event);
        for(int i=0;i<3;++i) { auto& child=children[i]; const auto waited=WaitForSingleObject(child.hProcess,60000); DWORD code=1; const bool got=GetExitCodeProcess(child.hProcess,&code)!=0;
            if(waited!=WAIT_OBJECT_0 || !got || code!=0) { std::ifstream diagnostic(root/"Saved"/("worker-"+std::to_string(i)+".log")); std::cerr << "save worker " << i << " wait=" << waited << " exit=" << code << " error=" << GetLastError() << "\n" << diagnostic.rdbuf(); }
            assert(waited==WAIT_OBJECT_0 && got && code==0); CloseHandle(child.hThread); CloseHandle(child.hProcess); }
        std::ifstream saved(root / "Saved/LuaSave.dat"); std::string line; int count=0;
        while(std::getline(saved,line)) if(line.find("776f726b6572")==0) ++count;
        assert(count==100);
    }
    { std::ofstream file(root / "Content/Scripts/CameraOwner.lua"); file << "return { BeginPlay=function() Camera.SetLocation(Vec3(0,0,5)) end }"; }
    { UWorld world; auto* actor=new AActor(); auto& component=actor->AddComponent<UScriptComponent>(); component.SetScriptPath("Content/Scripts/CameraOwner.lua"); world.Spawn(actor);
      world.SetScriptSubsystem(&scripts); world.SetInput(FInputStateTestAccess::HoldW()); world.BeginPlay(); world.Tick(.1f); assert(world.GetCamera().eye==glm::vec3(0,0,5));
      world.EndPlay(); component.ClearScriptPath(); world.BeginPlay(); world.Tick(.1f); assert(world.GetCamera().eye.z<5.f); world.EndPlay(); }
    { std::ofstream file(root / "Content/Scripts/BasicSpawns.lua"); file << "return { Tick=function(self) if not self.done then self.done=true; local cancelled=World.Spawn('Cube'); cancelled:Destroy(); assert(not cancelled:IsValid()); local c=World.Spawn('Cube'); assert(not c:IsValid()); HoldHandles(c,nil,nil); World.Spawn('Sphere'); World.Spawn('Plane'); World.Spawn('Light'); World.Spawn('DirectionalLight'); World.Spawn('EnvLight') end end }"; }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/BasicSpawns.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay(); world.Tick(.01f);
      assert(world.GetScene().Actors.size()==7); for(size_t i=1;i<=3;++i) assert(world.GetScene().Actors[i]->mesh && world.GetScene().Actors[i]->mesh->mesh);
      for(size_t i=4;i<=6;++i) assert(dynamic_cast<ALight*>(world.GetScene().Actors[i]));
      if(luaL_dostring(state,"assert(heldActor:IsValid())")!=LUA_OK) { std::cerr << lua_tostring(state,-1) << '\n'; return 1; } world.EndPlay(); }
    { std::ofstream file(root / "Content/Scripts/ContactOnce.lua"); file << "return { OnHit=function(self, other) Engine.Log(self.Actor.Name..' hit') end }"; }
    { UWorld world; auto* wall=new AActor(); wall->name="wall"; wall->SetPhysics(new UBoxComponent()); wall->physics->bSimulate=false; wall->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/ContactOnce.lua"); world.Spawn(wall);
      auto* body=new AActor(); body->name="body"; body->SetPhysics(new UBoxComponent()); body->physics->bAffectedByGravity=false; body->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/ContactOnce.lua"); world.Spawn(body);
      world.SetScriptSubsystem(&scripts); world.BeginPlay(); const auto start=logs.size();
      for(int i=0;i<3;++i) { body->SetActorLocation(glm::vec3(.75f,0,0)); world.Tick(.01f); }
      assert(logs.size()==start+2 && logs[start]=="wall hit" && logs[start+1]=="body hit"); world.EndPlay(); }
    { std::ofstream file(root / "Content/Scripts/TimerAfterError.lua"); file << "return { BeginPlay=function(self) Timer.After(.1,function() Engine.Log('timer survived') end) end, Tick=function(self) error('tick failed') end, EndPlay=function(self) Wait(0) end }"; }
    { std::ofstream file(root / "Content/Scripts/DelayedTickError.lua"); file << "return {BeginPlay=function() Timer.After(.2,function() Engine.Log('delayed timer survived') end) end, Tick=function() Engine.Log('delayed tick started'); Wait(.1); error('delayed tick failed') end}"; }
    { std::ofstream file(root / "Content/Scripts/SyncTickCancels.lua"); file << R"lua(
      return {Tick=function(self)
        self.count=(self.count or 0)+1
        if self.count==1 then
          local closer <close> = setmetatable({}, {__close=function() Engine.Log('pending tick closed'); Timer.After(0,function() Engine.Log('close timer ran') end) end})
          Wait(100); Engine.Log('old tick resumed')
        else error('later tick failed') end
      end}
    )lua"; }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/SyncTickCancels.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay(); const auto start=logs.size();
      world.Tick(.01f); world.Tick(.01f); world.Tick(.01f); world.Tick(101.f);
      int closed=0,timer=0,resumed=0,failed=0; for(size_t i=start;i<logs.size();++i) { closed+=logs[i]=="pending tick closed"; timer+=logs[i]=="close timer ran"; resumed+=logs[i]=="old tick resumed"; failed+=logs[i].find("later tick failed")!=std::string::npos; }
      assert(closed==1 && timer==1 && resumed==0 && failed==1); world.EndPlay(); }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/DelayedTickError.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay();
      const auto start=logs.size(); world.Tick(.01f); world.Tick(.05f); world.Tick(.06f); world.Tick(.15f); world.Tick(.2f);
      int started=0, failures=0, timers=0; for(size_t i=start;i<logs.size();++i) { started+=logs[i]=="delayed tick started"; failures+=logs[i].find("delayed tick failed")!=std::string::npos; timers+=logs[i]=="delayed timer survived"; }
      assert(started==2 && failures==1 && timers==1); world.EndPlay(); }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/TimerAfterError.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay(); const auto start=logs.size(); world.Tick(.05f); world.Tick(.1f); world.EndPlay();
      assert(logs.size()==start+3 && logs[start].find("tick failed")!=std::string::npos && logs[start+1]=="timer survived" && logs[start+2].find("Wait is not available during EndPlay")!=std::string::npos); }
    { std::ofstream file(root / "Content/Scripts/ThreadReuse.lua"); file << "local prior; return { Tick=function() local now=coroutine.running(); if prior then assert(prior==now); Engine.Log('thread reused') end; prior=now end }"; }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/ThreadReuse.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay(); const auto start=logs.size(); world.Tick(.01f); world.Tick(.01f); assert(logs.size()==start+1 && logs.back()=="thread reused"); world.EndPlay(); }
    { int owner; FModuleRegistrar registrar(&owner);
      registrar.RegisterLuaWorldBinding("Test.WorldExtension",[](lua_State* vm,int env,std::uint64_t token) {
          lua_newtable(vm); lua_pushinteger(vm,static_cast<lua_Integer>(token)); lua_pushcclosure(vm,[](lua_State* s)->int { auto token=static_cast<std::uint64_t>(lua_tointeger(s,lua_upvalueindex(1))); if(!ResolveLuaWorldToken(token)) return luaL_error(s,"world has ended"); lua_pushboolean(s,1); return 1; },1); lua_setfield(vm,-2,"Live"); lua_setfield(vm,env,"WorldExtension");
      });
      { std::ofstream file(root / "Content/Scripts/ExtensionA.lua"); file << "return { BeginPlay=function() assert(WorldExtension.Live()); assert(not pcall(function() Key.Space=1 end)); assert(not pcall(rawset,Key,'Space',1)); HoldKey(Key); HoldInput(WorldExtension.Live) end }"; }
      { std::ofstream file(root / "Content/Scripts/ExtensionB.lua"); file << "return { BeginPlay=function() assert(WorldExtension.Live() and SameKey(Key) and Key.Space==32); Engine.Log('world extension') end }"; }
      { UWorld world; auto* a=new AActor(); auto* b=new AActor(); a->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/ExtensionA.lua"); b->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/ExtensionB.lua"); world.Spawn(a); world.Spawn(b); world.SetScriptSubsystem(&scripts); const auto start=logs.size(); world.BeginPlay(); assert(logs.size()==start+1 && logs.back()=="world extension"); world.EndPlay();
        if(luaL_dostring(state,"assert(not pcall(heldInput))")!=LUA_OK) { std::cerr << lua_tostring(state,-1) << '\n'; return 1; } }
      { std::ofstream file(root / "Content/Scripts/ExtensionLater.lua"); file << "return { BeginPlay=function() assert(WorldExtension.Live()); Engine.Log('later extension') end }"; }
      { std::vector<std::string> laterLogs; UScriptSubsystem later([&](std::string_view s){laterLogs.emplace_back(s);}); later.SetProjectRoot(root); later.Init(); UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/ExtensionLater.lua"); world.Spawn(actor); world.SetScriptSubsystem(&later); world.BeginPlay(); assert(laterLogs.size()==1 && laterLogs[0]=="later extension"); world.EndPlay(); }
      registrar.UnregisterAll(); state=scripts.State(); assert(state); }
    { int result=LUA_ERRRUN; std::thread worker([&] { result=luaL_dostring(state,"assert(not pcall(function() return Time.Now end)); assert(not pcall(Engine.Log,'wrong thread'))"); }); worker.join();
      if(result!=LUA_OK) { std::cerr << lua_tostring(state,-1) << '\n'; return 1; } }
    { std::ofstream file(root / "Content/Scripts/HotMod.lua"); file << "return { value=1 }"; }
    { std::ofstream file(root / "Content/Scripts/HotReload.lua"); file << "local m=require('HotMod'); return { Properties={Speed=90}, BeginPlay=function(self) Engine.Log('old '..self.Speed) end, Tick=function(self) Engine.Log('old tick') end, EndPlay=function() Engine.Log('old end') end }"; }
    { UWorld world; auto* actor=new AActor(); auto& component=actor->AddComponent<UScriptComponent>(); component.SetScriptPath("Content/Scripts/HotReload.lua"); component.EditProperties()["Speed"]=123.0; world.Spawn(actor);
      world.SetScriptSubsystem(&scripts); world.InitializeSubsystems(EWorldKind::PIE); const auto start=logs.size(); world.BeginPlay(); assert(logs.back()=="old 123.0" || logs.back()=="old 123");
      { std::ofstream f(root / "Content/Scripts/HotReload.lua"); f << "this is not valid lua syntax"; } world.Tick(.3f); assert(logs.back()=="old tick");
      { std::ofstream f(root / "Content/Scripts/HotReload.lua"); f << "local m=require('HotMod'); return { Properties={Speed=90}, BeginPlay=function(self) Engine.Log('new '..self.Speed..' module '..m.value) end, Tick=function(self) Engine.Log('new tick') end }"; }
      world.Tick(.3f); assert(logs.size()>=start+5 && logs[logs.size()-3]=="old end" && (logs[logs.size()-2]=="new 123.0 module 1" || logs[logs.size()-2]=="new 123 module 1") && logs.back()=="new tick");
      { std::ofstream f(root / "Content/Scripts/HotMod.lua"); f << "return { value=222 }"; } world.Tick(.3f); assert((logs[logs.size()-2]=="new 123.0 module 222" || logs[logs.size()-2]=="new 123 module 222") && logs.back()=="new tick");
      { std::ofstream f(root / "Content/Scripts/HotReload.lua"); f << "return {BeginPlay=function() error('broken begin') end}"; } world.Tick(.3f); assert(logs.back().find("broken begin")!=std::string::npos);
      { std::ofstream f(root / "Content/Scripts/HotReload.lua"); f << "return {Properties={Speed=90}, BeginPlay=function(self) assert(self.Speed==123); Engine.Log('recovered begin') end, Tick=function() Engine.Log('recovered tick') end}"; } world.Tick(.3f); assert(logs[logs.size()-2]=="recovered begin" && logs.back()=="recovered tick"); world.EndPlay(); }
    { std::ofstream file(root / "Content/Scripts/OwnerModule.lua"); file << R"lua(
      assert(self==nil and CALLER_SECRET==nil); assert(math==math and math.floor==math.floor and rawget(math,'floor')==nil); assert(Vec3(1,2,3)==Vec3(1,2,3) and Color(1,0,0,1).r==1 and Quat.FromEuler(Vec3(0,0,0)):Rotate(Vec3(1,0,0))==Vec3(1,0,0)); assert(not pcall(function() math.escape=1 end) and not pcall(rawset,math,'escape',1)); assert(TestNested.inner.value==42 and not pcall(function() TestNested.inner.value=9 end)); local seen=false; for k in pairs(TestNested.inner) do if k=='value' then seen=true end end; assert(seen); MODULE_LEAK='private'; local HUD=UI; local store=Save.Set; local changeLevel=Game.LoadLevel; local M={}; function M.run() local t=HUD.AddText('alive'); t:SetText('second owner'); store('module-owner',7); changeLevel('Content/Next.world'); Engine.Log('module owner survived') end; return M
    )lua"; }
    { std::ofstream file(root / "Content/Scripts/OwnerFirst.lua"); file << "CALLER_SECRET=123; local m=require('OwnerModule'); assert(MODULE_LEAK==nil and TestNested.inner.value==42); return { BeginPlay=function() Events.Emit('shared-module',m.run) end }"; }
    { std::ofstream file(root / "Content/Scripts/OwnerSecond.lua"); file << "local held; local m=require('OwnerModule'); return { BeginPlay=function() Events.On('shared-module',function(fn) held=fn end); Events.On('invoke-module',function() held() end) end }"; }
    { std::ofstream f(root / "Content/Scripts/OwnerEmitter.lua"); f << "return {Tick=function(self) if not self.done then self.done=true; Events.Emit('invoke-module') end end}"; }
    { FWidgetApplication app; app.SetViewportRect({0,0},{300,240}); UWorld world; auto* a=new AActor(); auto* b=new AActor(); auto* c=new AActor();
      a->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/OwnerFirst.lua"); b->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/OwnerSecond.lua"); c->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/OwnerEmitter.lua"); world.Spawn(b); world.Spawn(a); world.Spawn(c);
      world.SetWidgetApp(&app); world.SetScriptSubsystem(&scripts); const auto start=logs.size(); world.BeginPlay(); assert(world.Destroy(a)); world.Tick(.01f); assert(world.Destroy(c));
      assert(logs.size()==start+1 && logs.back()=="module owner survived" && app.HasRoots() && world.TakeLuaLevel()==fs::canonical(root / "Content/Next.world")); world.EndPlay(); }
    { std::ofstream f(root / "Content/Scripts/FailedAtStart.lua"); f << "return {BeginPlay=function() error('startup bad') end}"; }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/FailedAtStart.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.InitializeSubsystems(EWorldKind::PIE); world.BeginPlay();
      { std::ofstream f(root / "Content/Scripts/FailedAtStart.lua"); f << "return {BeginPlay=function() Engine.Log('startup recovered') end, Tick=function() Engine.Log('startup tick') end}"; }
      world.Tick(.3f); assert(logs[logs.size()-2]=="startup recovered" && logs.back()=="startup tick"); world.EndPlay(); }
    { std::ofstream f(root / "Content/Scripts/NeedsMissing.lua"); f << "local m=require('MissingThenFixed'); return {BeginPlay=function() Engine.Log(m.value) end}"; }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/NeedsMissing.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.InitializeSubsystems(EWorldKind::PIE); world.BeginPlay();
      { std::ofstream f(root / "Content/Scripts/MissingThenFixed.lua"); f << "return {value='missing module recovered'}"; } world.Tick(.3f); assert(logs.back()=="missing module recovered"); world.EndPlay(); }
    { std::ofstream(root / "Content/Scripts/SyntaxThenFixed.lua") << "this is not valid Lua"; std::ofstream(root / "Content/Scripts/NeedsSyntax.lua") << "local m=require('SyntaxThenFixed'); return {BeginPlay=function() Engine.Log(m.value) end}"; }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/NeedsSyntax.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.InitializeSubsystems(EWorldKind::PIE); world.BeginPlay();
      std::ofstream(root / "Content/Scripts/SyntaxThenFixed.lua") << "return {value='syntax module recovered'}"; world.Tick(.3f); assert(logs.back()=="syntax module recovered"); world.EndPlay(); }
    { std::ofstream(root / "Content/Scripts/GoodPoll.lua") << "return {v='old good'}"; std::ofstream(root / "Content/Scripts/BadPoll.lua") << "return {v=1}";
      std::ofstream f(root / "Content/Scripts/PollDriver.lua"); f << "local a=require('BadPoll'); local b=require('GoodPoll'); return {BeginPlay=function() Engine.Log(b.v) end}"; }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/PollDriver.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.InitializeSubsystems(EWorldKind::PIE); world.BeginPlay(); assert(logs.back()=="old good");
      std::ofstream(root / "Content/Scripts/BadPoll.lua") << "this is broken"; std::ofstream(root / "Content/Scripts/GoodPoll.lua") << "return {v='new good'}"; world.Tick(.3f); assert(logs.back()=="new good"); world.EndPlay(); }
    { std::ofstream(root / "Content/Scripts/CountedModule.lua") << "return {value=1}"; std::ofstream(root / "Content/Scripts/CountedActor.lua") << "local m=require('CountedModule'); return {}"; }
    { UWorld world; for(int i=0;i<8;++i) { auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/CountedActor.lua"); world.Spawn(actor); } world.SetScriptSubsystem(&scripts); world.InitializeSubsystems(EWorldKind::PIE); world.BeginPlay(); const auto before=scripts.ScriptRefreshCount(); world.Tick(.3f); const auto checks=scripts.ScriptRefreshCount()-before; assert(checks==9); world.EndPlay(); }
    { std::ofstream(root / "Content/Scripts/ModuleWait.lua") << "local delay=Wait; return {run=function() delay(0); Engine.Log('module wait resumed') end}"; std::ofstream(root / "Content/Scripts/ModuleWaitActor.lua") << "local m=require('ModuleWait'); return {Tick=function(self) if not self.done then self.done=true; m.run() end end}"; }
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/ModuleWaitActor.lua"); world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay(); const auto start=logs.size(); world.Tick(.01f); assert(logs.size()==start); world.Tick(.01f); assert(logs.size()==start+1 && logs.back()=="module wait resumed"); world.EndPlay(); }
    { TestLevelEngine engine; engine.Prepare(root); auto* before=engine.Current(); before->QueueLuaLevel(fs::canonical(root / "Content/Next.world"),fs::canonical(root));
      assert(engine.Current()==before && before->GetScene().Actors[0]->name=="old"); engine.Apply(); assert(engine.Current()!=before && engine.Current()->GetScene().Actors[0]->name=="next level actor"); }
    { TestLevelEngine engine; engine.Prepare(root); auto* before=engine.Current(); const auto path=root/"Content/Checked.world";
      for(const auto& bad: {std::string(),std::string("garbage"),std::string("WorldFormat = 3\n[World]\n[Actor]\nType = Actor\nLoc = 1 2\n")}) {
          std::ofstream(path,std::ios::binary|std::ios::trunc) << bad; before->QueueLuaLevel(fs::canonical(path),fs::canonical(root)); engine.Apply();
          assert(engine.Current()==before && before->GetScene().Actors[0]->name=="old");
      }
      UWorld empty; std::ofstream(path,std::ios::binary|std::ios::trunc) << FWorldSerializer::Save(empty);
      before->QueueLuaLevel(fs::canonical(path),fs::canonical(root)); engine.Apply(); assert(engine.Current()!=before && engine.Current()->GetScene().Actors.empty());
    }
    { TestLevelEngine engine; engine.Prepare(root); auto* before=engine.Current(); const auto path=root/"Content/LegacyActor.world";
      std::ofstream(path) << "WorldFormat = 3\n[Actor]\nType = Actor\nName = legacy\n";
      before->QueueLuaLevel(fs::canonical(path),fs::canonical(root)); engine.Apply(); assert(engine.Current()!=before && engine.Current()->GetScene().Actors[0]->name=="legacy"); }
    { TestLevelEngine engine; engine.Prepare(root); auto* before=engine.Current(); const auto path=root/"Content/Bom.world";
      fs::copy_file("Test/Fixtures/GameEngineTypes.world",path,fs::copy_options::overwrite_existing);
      before->QueueLuaLevel(fs::canonical(path),fs::canonical(root)); engine.Apply();
      assert(engine.Current()!=before && engine.Current()->GetScene().Actors[0]->name=="EngineTypes"); }
    { TestLevelEngine engine; engine.Prepare(root); auto* before=engine.Current(); const auto path=root/"Content/Spaced.world";
      std::ofstream(path) << "WorldFormat = 3\n[ World ]\n[ Actor ]\nType = Actor\nName = spaced\n";
      before->QueueLuaLevel(fs::canonical(path),fs::canonical(root)); engine.Apply(); assert(engine.Current()!=before && engine.Current()->GetScene().Actors[0]->name=="spaced"); }
    {
      std::ofstream(root/"Content/Scripts/OutgoingLevel.lua") << "return {Tick=function(self) if not self.sent then self.sent=true; Game.LoadLevel('Content/LiveTarget.world') end end, EndPlay=function() Engine.Log('outgoing ended') end}";
      std::ofstream(root/"Content/Scripts/IncomingLevel.lua") << "return {BeginPlay=function() Engine.Log('incoming started') end}";
      { UWorld target; auto* actor=new AActor(); actor->name="incoming"; actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/IncomingLevel.lua"); target.Spawn(actor); std::ofstream(root/"Content/LiveTarget.world") << FWorldSerializer::Save(target); }
      std::vector<std::string> messages; TestLevelEngine engine; engine.Prepare(root,"Content/Scripts/OutgoingLevel.lua",[&](std::string_view value){messages.emplace_back(value);});
      auto* old=engine.Current(); old->Tick(.5f); assert(old->PendingLuaLevelRoot()==fs::canonical(root)); engine.Apply();
      assert(engine.Current()!=old && engine.Current()->GetScene().Actors[0]->name=="incoming");
      assert(messages.size()>=2 && messages[messages.size()-2]=="outgoing ended" && messages.back()=="incoming started");
    }
    {
      int owner=0; FComponentFactory::Register("LevelProxyFailure",[]()->UActorComponent*{return new LevelProxyFailure;},&owner);
      { UWorld target; auto* actor=new AActor(); actor->AddComponent<LevelProxyFailure>(); target.Spawn(actor); std::ofstream(root/"Content/LiveTarget.world") << FWorldSerializer::Save(target); }
      std::vector<std::string> messages; TestLevelEngine engine; engine.Prepare(root,"Content/Scripts/OutgoingLevel.lua",[&](std::string_view value){messages.emplace_back(value);});
      auto* old=engine.Current(); old->Tick(.5f); auto clock=engine.Scripts()->CoreState().lock(); const auto before=clock->now; engine.Apply();
      assert(engine.Current()==old && clock->now==before && std::find(messages.begin(),messages.end(),"outgoing ended")==messages.end());
      FComponentFactory::UnregisterModule(&owner);
    }
    {
      int owner=0; FComponentFactory::Register("LevelReadFailure",[]()->UActorComponent*{return new LevelReadFailure;},&owner);
      FComponentFactory::Register("LevelProxyFailure",[]()->UActorComponent*{return new LevelProxyFailure;},&owner);
      TestLevelEngine engine; engine.Prepare(root); auto* before=engine.Current(); auto* scene=before->GetRenderScene(); const auto path=root/"Content/Failing.world";
      for(const char* type:{"LevelReadFailure","LevelProxyFailure"}) {
          { UWorld target; auto* actor=new AActor(); if(std::string(type)=="LevelReadFailure") actor->AddComponent<LevelReadFailure>(); else actor->AddComponent<LevelProxyFailure>(); target.Spawn(actor); std::ofstream(path) << FWorldSerializer::Save(target); }
          before->QueueLuaLevel(fs::canonical(path),fs::canonical(root)); engine.Apply();
          assert(engine.Current()==before && before->GetRenderScene()==scene && before->GetScene().Actors[0]->name=="old");
      }
      FComponentFactory::UnregisterModule(&owner);
    }
    {
      const auto inside=root / "Content/LevelSwap", backup=root / "Content/LevelSwapBackup", outside=root / "ExternalLevel";
      fs::create_directories(inside); fs::create_directories(outside);
      { UWorld safe; auto* actor=new AActor(); actor->name="safe"; safe.Spawn(actor); std::ofstream(inside / "next.world") << FWorldSerializer::Save(safe); }
      { UWorld escaped; auto* actor=new AActor(); actor->name="escaped"; escaped.Spawn(actor); std::ofstream(outside / "next.world") << FWorldSerializer::Save(escaped); }
      TestLevelEngine engine; engine.Prepare(root); auto* before=engine.Current();
      before->QueueLuaLevel(fs::canonical(inside / "next.world"),fs::canonical(root)); fs::rename(inside,backup); assert(CreateLevelJunction(outside,inside));
      engine.Apply(); assert(engine.Current()==before && before->GetScene().Actors[0]->name=="old");
      assert(RemoveDirectoryW(inside.c_str())); fs::rename(backup,inside);
      before->QueueLuaLevel(fs::canonical(inside / "next.world"),fs::canonical(root)); engine.Apply();
      assert(engine.Current()!=before && engine.Current()->GetScene().Actors[0]->name=="safe");
    }
    { std::ofstream file(root / "Content/Scripts/Properties.lua"); file << R"lua(
      local M={Properties={Speed=90,Count={Type='int',Default=3},Enabled=true,Title='default',Offset=Vec3(1,2,3),Tint=Color(.1,.2,.3,1)}}
      function M:BeginPlay()
        assert(self.Speed==123.5 and math.type(self.Count)=='integer' and self.Count==3 and not self.Enabled and self.Title=='line\nvalue')
        assert(self.Offset==Vec3(4,5,6) and math.abs(self.Tint.r-.8)<.0001)
        Engine.Log('properties applied')
      end
      return M
    )lua"; }
    { UWorld source; auto* actor=new AActor(); auto& component=actor->AddComponent<UScriptComponent>(); component.SetScriptPath("Content/Scripts/Properties.lua"); source.Spawn(actor);
      const auto start=logs.size(); if(!component.RefreshEditorProperties(scripts)) { for(size_t i=start;i<logs.size();++i) std::cerr<<logs[i]<<"\n"; return 1; } assert(logs.size()==start && component.PropertyDefaults().size()==6 && std::holds_alternative<double>(component.PropertyDefaults().at("Speed")));
      auto& values=component.EditProperties(); values["Old"]=std::int64_t(9); values["Count"]=3.0; values["Speed"]=123.5; values["Enabled"]=false; values["Title"]=std::string("line\nvalue"); values["Offset"]=glm::vec3(4,5,6); values["Tint"]=glm::vec4(.8f,.2f,.3f,1.f);
      const auto saved=FWorldSerializer::Save(source); std::unique_ptr<UWorld> loaded(FWorldSerializer::Load(saved)); assert(loaded && loaded->GetScene().Actors.size()==1);
      auto* restored=loaded->GetScene().Actors[0]->FindComponent<UScriptComponent>(); assert(restored && restored->Properties().size()==7 && std::get<double>(restored->Properties().at("Speed"))==123.5);
      assert(restored->RefreshEditorProperties(scripts) && restored->Properties().count("Old")==1 && FWorldSerializer::Save(*loaded).find("4f6c64,i,39")!=std::string::npos);
      auto corrupt=saved; auto offset=corrupt.find("4f6c64,i,39"); assert(offset!=std::string::npos); corrupt.replace(offset,11,"4f6c64,i,zz");
      std::unique_ptr<UWorld> repaired(FWorldSerializer::Load(corrupt)); assert(repaired); auto* good=repaired->GetScene().Actors[0]->FindComponent<UScriptComponent>(); assert(good && good->ScriptPath()=="Content/Scripts/Properties.lua" && good->Properties().count("Speed") && !good->Properties().count("Old"));
      loaded->SetScriptSubsystem(&scripts); loaded->BeginPlay(); assert(logs.size()==start+1 && logs.back()=="properties applied"); loaded->EndPlay(); }
    { std::ofstream(root / "Content/Scripts/SchemaRevision.lua") << "return {Properties={Speed=90}}";
      UScriptComponent first,second; first.SetScriptPath("Content/Scripts/SchemaRevision.lua"); second.SetScriptPath("Content/Scripts/SchemaRevision.lua");
      assert(first.RefreshEditorProperties(scripts) && second.RefreshEditorProperties(scripts)); first.EditProperties()["Speed"]=90.5;
      std::ofstream(root / "Content/Scripts/SchemaRevision.lua") << "return {Properties={Speed=90.5,Added=true}}";
      assert(first.RefreshEditorProperties(scripts) && second.RefreshEditorProperties(scripts)); assert(first.PropertyDefaults().count("Added") && second.PropertyDefaults().count("Added") && std::get<double>(first.Properties().at("Speed"))==90.5);
      first.SetScriptPath("Content/Scripts/Properties.lua"); assert(first.Properties().empty()); }
    { std::ofstream(root / "Content/Scripts/InspectionModule.lua") << "return {Speed=12}";
      std::ofstream(root / "Content/Scripts/InspectionConsumer.lua") << "local m=require('InspectionModule'); return {Properties={Speed=m.Speed}}";
      UScriptComponent first,second; first.SetScriptPath("Content/Scripts/InspectionConsumer.lua"); second.SetScriptPath("Content/Scripts/InspectionConsumer.lua");
      assert(first.RefreshEditorProperties(scripts) && second.RefreshEditorProperties(scripts));
      assert(std::get<double>(first.PropertyDefaults().at("Speed"))==12);
      std::ofstream(root / "Content/Scripts/InspectionModule.lua") << "return {Speed=12345}";
      assert(first.RefreshEditorProperties(scripts) && second.RefreshEditorProperties(scripts));
      assert(std::get<double>(first.PropertyDefaults().at("Speed"))==12345 && std::get<double>(second.PropertyDefaults().at("Speed"))==12345); }
    {
      std::ofstream(root / "Content/Scripts/InspectMissingConsumer.lua") << "local m=require('InspectMissingDependency'); return {Properties={Speed=m.Speed}}";
      UScriptComponent missing; missing.SetScriptPath("Content/Scripts/InspectMissingConsumer.lua"); assert(!missing.RefreshEditorProperties(scripts));
      std::ofstream(root / "Content/Scripts/InspectMissingDependency.lua") << "return {Speed=77}";
      assert(missing.RefreshEditorProperties(scripts) && std::get<double>(missing.PropertyDefaults().at("Speed"))==77);
      std::ofstream(root / "Content/Scripts/InspectBrokenDependency.lua") << "invalid lua !!!";
      std::ofstream(root / "Content/Scripts/InspectBrokenConsumer.lua") << "local m=require('InspectBrokenDependency'); return {Properties={Speed=m.Speed}}";
      UScriptComponent broken; broken.SetScriptPath("Content/Scripts/InspectBrokenConsumer.lua"); assert(!broken.RefreshEditorProperties(scripts));
      std::ofstream(root / "Content/Scripts/InspectBrokenDependency.lua") << "return {Speed=88}";
      assert(broken.RefreshEditorProperties(scripts) && std::get<double>(broken.PropertyDefaults().at("Speed"))==88);
    }
    {
      const auto outside=root/"OutsideScripts"; fs::create_directory(outside);
      std::ofstream(outside/"Module.lua") << "return {Speed=66}";
      const auto link=root/"Content/Scripts/Denied"; assert(CreateLevelJunction(outside,link));
      std::ofstream(root/"Content/Scripts/DeniedConsumer.lua") << "local m=require('Denied.Module'); return {Properties={Speed=m.Speed}}";
      UScriptComponent denied; denied.SetScriptPath("Content/Scripts/DeniedConsumer.lua");
      assert(!denied.RefreshEditorProperties(scripts)); const auto after=logs.size();
      for(int i=0;i<30;++i) assert(!denied.RefreshEditorProperties(scripts));
      assert(logs.size()==after);
      assert(fs::remove(link)); fs::create_directory(link); std::ofstream(link/"Module.lua") << "return {Speed=67}";
      assert(denied.RefreshEditorProperties(scripts) && std::get<double>(denied.PropertyDefaults().at("Speed"))==67);
    }
    {
      const auto huge=[&](const fs::path& path) { std::ofstream f(path,std::ios::binary); std::string block(8192,' '); for(int i=0;i<513;++i) f.write(block.data(),block.size()); f << "return {}"; };
      huge(root / "Content/Scripts/InspectionHugeMain.lua");
      UScriptComponent main; main.SetScriptPath("Content/Scripts/InspectionHugeMain.lua");
      const auto before=logs.size(); assert(!main.RefreshEditorProperties(scripts));
      assert(logs.size()>before && logs.back().find("inspection limit")!=std::string::npos);
      const auto after=logs.size(); assert(!main.RefreshEditorProperties(scripts) && logs.size()==after);
      std::ofstream(root / "Content/Scripts/InspectionBoundedModule.lua") << "return {Value=17}";
      std::ofstream(root / "Content/Scripts/InspectionBoundedConsumer.lua") << "local m=require('InspectionBoundedModule'); return {Properties={Value=m.Value}}";
      UScriptComponent consumer; consumer.SetScriptPath("Content/Scripts/InspectionBoundedConsumer.lua");
      assert(consumer.RefreshEditorProperties(scripts) && std::get<double>(consumer.PropertyDefaults().at("Value"))==17);
      huge(root / "Content/Scripts/InspectionBoundedModule.lua");
      const auto beforeModule=logs.size(); assert(consumer.RefreshEditorProperties(scripts));
      assert(logs.size()>beforeModule && std::get<double>(consumer.PropertyDefaults().at("Value"))==17);
    }
    { std::ofstream(root / "Content/Scripts/InspectRetry.lua") << "error('inspection fails once')";
      UScriptComponent component; component.SetScriptPath("Content/Scripts/InspectRetry.lua"); const auto start=logs.size();
      assert(!component.RefreshEditorProperties(scripts)); const auto afterFailure=logs.size(); assert(afterFailure==start+1);
      for(int i=0;i<10;++i) assert(!component.RefreshEditorProperties(scripts)); assert(logs.size()==afterFailure);
      std::ofstream(root / "Content/Scripts/InspectRetry.lua") << "return {Properties={Speed=90}}"; assert(component.RefreshEditorProperties(scripts)); assert(component.PropertyDefaults().count("Speed"));
      std::ofstream(root / "Content/Scripts/InspectRetry.lua") << "error('inspection fails after success')"; assert(component.RefreshEditorProperties(scripts)); const auto afterSecondFailure=logs.size(); assert(afterSecondFailure==afterFailure+1);
      for(int i=0;i<10;++i) assert(component.RefreshEditorProperties(scripts)); assert(logs.size()==afterSecondFailure && component.PropertyDefaults().count("Speed"));
      std::ofstream(root / "Content/Scripts/InspectRetry.lua") << "return {Properties={Speed=91,Ready=true}}"; assert(component.RefreshEditorProperties(scripts) && component.PropertyDefaults().count("Ready")); }
    { std::ofstream(root / "Content/Scripts/InspectIntString.lua") << "return {Properties={Count={Type='int',Default='3'}}}";
      std::ofstream(root / "Content/Scripts/InspectIntFloat.lua") << "return {Properties={Count={Type='int',Default=3.0}}}"; FLuaProperties defaults;
      assert(!scripts.InspectProperties("Content/Scripts/InspectIntString.lua",defaults)); assert(!scripts.InspectProperties("Content/Scripts/InspectIntFloat.lua",defaults)); }
    { std::ofstream f(root / "Content/Scripts/InspectOnly.lua"); f << "assert(World==nil and UI==nil and Save==nil and Audio==nil and Events==nil and Camera==nil and Timer==nil and Wait==nil and Engine==nil and Log==nil); return {Properties={Count={Type='int',Default=3}}}"; }
    { FLuaProperties defaults; assert(scripts.InspectProperties("Content/Scripts/InspectOnly.lua",defaults) && std::get<std::int64_t>(defaults.at("Count"))==3); }
    { const std::vector<std::pair<const char*,const char*>> attacks={
        {"InspectPcall.lua","while true do pcall(function() while true do end end) end"},
        {"InspectCoroutine.lua","while true do coroutine.resume(coroutine.create(function() while true do end end)) end"},
        {"InspectRequire.lua","while true do pcall(require,'Loop') end"},
        {"InspectFinalizer.lua","setmetatable({}, {__gc=function() while true do end end}); return {}"},
        {"InspectPattern.lua","return { Properties={x=('a'):rep(40):match(('a?'):rep(40)..('a'):rep(40))} }"},
        {"InspectMemory.lua","local s='x'; for i=1,30 do s=s..s end; return {}"} };
      for(const auto& attack:attacks) { std::ofstream(root / "Content/Scripts" / attack.first) << attack.second; FLuaProperties defaults; auto started=std::chrono::steady_clock::now(); assert(!scripts.InspectProperties(std::filesystem::path("Content/Scripts")/attack.first,defaults)); assert(std::chrono::steady_clock::now()-started<std::chrono::seconds(3)); }
      if(luaL_dostring(state,"assert(('hello'):sub(1,2)=='he')")!=LUA_OK) { std::cerr<<lua_tostring(state,-1)<<'\n'; return 1; } }
    { std::ofstream f(root / "Content/Scripts/InspectHugeSource.lua",std::ios::binary); const std::string chunk(8192,' '); for(int i=0;i<513;++i) f.write(chunk.data(),chunk.size()); f << "return {}"; }
    { FLuaProperties defaults; assert(!scripts.InspectProperties("Content/Scripts/InspectHugeSource.lua",defaults)); }
    { lua_gc(state,LUA_GCSTOP); if(luaL_dostring(state,"finalizer_blocked=true; local x=setmetatable({}, {__gc=function() if finalizer_blocked then while true do end end end}); x=nil")!=LUA_OK) { std::cerr<<lua_tostring(state,-1)<<'\n'; return 1; }
      FLuaProperties defaults; const auto started=std::chrono::steady_clock::now(); assert(scripts.InspectProperties("Content/Scripts/InspectOnly.lua",defaults)); assert(std::chrono::steady_clock::now()-started<std::chrono::seconds(3));
      if(luaL_dostring(state,"finalizer_blocked=false")!=LUA_OK) return 1; lua_gc(state,LUA_GCRESTART); lua_gc(state,LUA_GCCOLLECT); }
    { std::ofstream(root / "Content/Scripts/InspectVectors.lua") << "for i=1,500000 do local v=Vec3(i,0,0) end";
      lua_gc(state,LUA_GCCOLLECT); FLuaProperties defaults; assert(!scripts.InspectProperties("Content/Scripts/InspectVectors.lua",defaults)); const auto baseline=lua_gc(state,LUA_GCCOUNT);
      for(int i=0;i<5;++i) assert(!scripts.InspectProperties("Content/Scripts/InspectVectors.lua",defaults));
      const auto after=lua_gc(state,LUA_GCCOUNT); if(after>baseline+2048) { std::cerr<<"inspection vector memory grew "<<after-baseline<<" KB\n"; return 1; } }
    { std::ofstream file(root / "Content/Scripts/InfiniteProperties.lua"); file << "while true do end"; }
    { FLuaProperties defaults; assert(!scripts.InspectProperties("Content/Scripts/InfiniteProperties.lua",defaults)); }
    fs::create_directories(root / "Content/Scripts/Folder");
    { std::ofstream f(root / "Content/Scripts/Folder/Mod.lua"); f << "return { value=41 }"; }
    { std::ofstream f(root / "Content/Scripts/CycleA.lua"); f << "return require('CycleB')"; }
    { std::ofstream f(root / "Content/Scripts/CycleB.lua"); f << "return require('CycleA')"; }
    { std::ofstream f(root / "Content/Scripts/RequireTest.lua"); f << R"lua(
      local m=require('Folder.Mod'); assert(m==require('Folder.Mod')); m.value=m.value+1
      assert(not pcall(require,'../escape') and not pcall(require,'C:/escape') and not pcall(require,'Missing'))
      local ok, err=pcall(require,'CycleA'); assert(not ok and string.find(err,'cycle'))
      return { BeginPlay=function() Engine.Log('module '..m.value) end }
    )lua"; }
    { UWorld requireWorld; const auto worldId=requireWorld.RenderHistoryId; const auto start=logs.size(); auto one=scripts.CreateScriptInstance("Content/Scripts/RequireTest.lua","require A",[](lua_State* L){lua_pushnil(L);},worldId);
      auto two=scripts.CreateScriptInstance("Content/Scripts/RequireTest.lua","require B",[](lua_State* L){lua_pushnil(L);},worldId);
      if (!one || !two) { for(size_t i=start;i<logs.size();++i) std::cerr << logs[i] << "\n"; return 1; }
      assert(one->BeginPlay() && two->BeginPlay()); assert(logs.size()==start+2 && logs[start]=="module 42" && logs[start+1]=="module 42");
      one.reset(); two.reset(); scripts.ClearRequireWorld(worldId);
      auto fresh=scripts.CreateScriptInstance("Content/Scripts/RequireTest.lua","require new",[](lua_State* L){lua_pushnil(L);},worldId);
      assert(fresh && fresh->BeginPlay() && logs.back()=="module 42"); fresh.reset(); scripts.ClearRequireWorld(worldId); }
    UnregisterClassInfoModule(&reflectionOwner);
    scripts.Shutdown(); fs::remove_all(root);
    std::cout << "PASS Lua core bindings and sandbox in VM and instance\n";
}
