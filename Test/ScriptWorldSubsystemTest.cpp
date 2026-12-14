#include "UWorld.h"
#include "UScriptSubsystem.h"
#include "UScriptWorldSubsystem.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
namespace fs = std::filesystem;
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
