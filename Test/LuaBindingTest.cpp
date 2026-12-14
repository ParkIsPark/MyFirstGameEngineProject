// Recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name LuaBindingTest
// Prerequisite: Engine.sln Debug|Win32. Deliberately outside Test.vcxproj.
#include "UScriptSubsystem.h"
#include "LuaInclude.h"
#include "FLuaSol.h"
#include "UWorld.h"
#include "AActor.h"
#include "UScriptComponent.h"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

int main()
{
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("lua-core-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "Content/Scripts");
    const char* checks = R"lua(
        assert(io == nil and os == nil and package == nil)
        assert(ExtensionValue() == 42)
        local a, b = Vec3(1, 2, 3), Vec3(4, 5, 6)
        assert(getmetatable(a) == false and getmetatable(Time) == false)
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
    { std::ofstream file(root / "Content/Scripts/Clock.lua");
      file << "function Tick(dt) assert(math.abs(Time.Delta-dt)<.0001 and math.abs(Time.Now-.25)<.0001); Engine.Log('world time') end"; }
    { UWorld world; auto* actor = new AActor();
      actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Clock.lua");
      world.Spawn(actor); world.SetScriptSubsystem(&scripts); world.BeginPlay(); world.Tick(.25f); world.EndPlay(); }
    assert(logs.size() == 9 && logs.back() == "world time");
    scripts.Shutdown(); fs::remove_all(root);
    std::cout << "PASS Lua core bindings and sandbox in VM and instance\n";
}
