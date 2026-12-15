#include "../../Engine/Framework/FGameModuleHost.h"
#include "../../Engine/Serialization/FArchive.h"
#include "../../Engine/World/AActor.h"
#include "../../Engine/World/UWorld.h"
#include "../../Engine/Mesh/UMeshComponent.h"
#include "../../Engine/Serialization/FWorldSerializer.h"
#include <cassert>
#include <filesystem>
#include <memory>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <crtdbg.h>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "../../Engine/Core/Reflection/FClassInfo.h"
#include "../../Engine/Script/UScriptWorldSubsystem.h"
#include "../../Engine/Script/UScriptSubsystem.h"
#include "../../Engine/Script/UScriptComponent.h"
int main(int argc, char** argv) {
    _CrtSetReportMode(_CRT_ASSERT,_CRTDBG_MODE_FILE); _CrtSetReportFile(_CRT_ASSERT,_CRTDBG_FILE_STDERR);
    assert(argc == 5);
    namespace fs = std::filesystem;
    {
        const fs::path built = fs::absolute("ScavengeTest/Game.dll");
        const auto base = built.parent_path() / "HotReload";
        DWORD deadPid = 0;
        for (DWORD pid = 0xfffffffc; pid > 0xffff0000; --pid) {
            HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
            if (process) CloseHandle(process);
            else if (GetLastError() == ERROR_INVALID_PARAMETER) { deadPid = pid; break; }
        }
        assert(deadPid);
        const auto live = base / std::to_wstring((uint64_t(GetCurrentProcessId()) << 32) | 1);
        const auto dead = base / std::to_wstring((uint64_t(deadPid) << 32) | 1);
        fs::create_directories(live); fs::create_directories(dead);
        { std::ofstream(live / "Game.dll") << "live"; std::ofstream(dead / "Game.dll") << "dead"; }
        FGameModuleHost::ScavengeCopies(built);
        assert(fs::exists(live / "Game.dll") && !fs::exists(dead));
        fs::remove(live / "Game.dll");
        FGameModuleHost::ScavengeCopies(built);
        assert(fs::exists(live)); // A live owner may still be copying its DLL.
    }
    FActorFactory::Register("UnownedExternal", []() -> AActor* { return new AActor(); });
    assert(!FActorFactory::Has("UnownedExternal"));
    FGameModuleHost host;
    assert(!host.Load(argv[3]));
    assert(!host.Load(argv[4]));
    assert(host.Load(argv[1]));
    fs::create_directories("Content/Scripts");
    { std::ofstream file("Content/Scripts/FixtureA.lua"); file << "return { BeginPlay=function() assert(FixtureWorldToken and FixtureVersion()=='A'); Engine.Log('module A') end }"; }
    { std::ofstream file("Content/Scripts/FixtureNone.lua"); file << "return { BeginPlay=function() assert(FixtureVersion==nil); Engine.Log('module removed') end }"; }
    { std::ofstream file("Content/Scripts/FixtureB.lua"); file << "return { BeginPlay=function() assert(FixtureWorldToken and FixtureVersion()=='B'); Engine.Log('module B') end }"; }
    std::vector<std::string> luaLogs; UScriptSubsystem lua([&](std::string_view s){luaLogs.emplace_back(s);}); lua.SetProjectRoot(fs::current_path()); lua.Init();
    auto luaWorld=std::make_unique<UWorld>(); auto* scripted=new AActor(); scripted->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/FixtureA.lua"); luaWorld->Spawn(scripted); luaWorld->SetScriptSubsystem(&lua); luaWorld->BeginPlay();
    assert(luaLogs.size()==1 && luaLogs.back()=="module A");
    assert(FActorFactory::Has("TestSpinner"));
    { std::unique_ptr<AActor> actor(FActorFactory::Create("TestSpinner")); assert(actor && actor->name == "A"); }
    UWorld liveWorld;
    liveWorld.InitializeSubsystems(EWorldKind::Editor);
    auto types = FWorldSubsystemCollection::Types();
    auto fixture=std::find_if(types.begin(),types.end(),[](const auto& type){ return type.name=="FixtureSubsystem"; });
    assert(fixture!=types.end());
    std::unique_ptr<UWorldSubsystem> setting(fixture->create());
    const auto* info=FindClassInfo("FixtureSubsystem", EClassKind::WorldSubsystem);
    assert(info && setting);
    float rate=7.5f;
    WriteProp(info->props[0],info->fromWorldSubsystem(setting.get()),&rate);
    std::string label="hash# equals= newline\ntext";
    WriteProp(info->props[1],info->fromWorldSubsystem(setting.get()),&label);
    const std::vector<std::string> scriptPaths={"Scripts/\xED\x95\x9C\xEA\xB8\x80.lua"};
    std::string scriptError;
    assert(UScriptWorldSubsystem::SaveSettings(scriptPaths,false,scriptError));
    assert(FWorldSubsystemCollection::SaveSettings("FixtureSubsystem",*setting));
    assert(UScriptWorldSubsystem::LoadSettings()==scriptPaths);
    const auto preserved=FWorldSubsystemCollection::SnapshotSettings("FixtureSubsystem",*setting);
    const auto ini=fs::path("Config/GameSettings.ini"), backup=fs::path("Config/GameSettings.ini.test-backup");
    fs::rename(ini,backup); fs::create_directory(ini);
    const bool saveFailed = !FWorldSubsystemCollection::SaveSettings("FixtureSubsystem",*setting);
    fs::remove(ini); fs::rename(backup,ini); assert(saveFailed);
    float changed=99.f; WriteProp(info->props[0],info->fromWorldSubsystem(setting.get()),&changed);
    assert(FWorldSubsystemCollection::RestoreSettings("FixtureSubsystem",*setting,preserved));
    assert(*reinterpret_cast<float*>(static_cast<char*>(info->fromWorldSubsystem(setting.get()))+info->props[0].offset)==rate);
    setting.reset();
    types.clear();
    info=nullptr;
    std::string snapshot;
    {
        UWorld world;
        auto* actor = FActorFactory::Create("TestSpinner");
        assert(actor); actor->name = "SavedSpinner";
        for (const auto& component : actor->Components()) if (auto* mesh = dynamic_cast<UMeshComponent*>(component.get())) {
            if (mesh->defaultSubobjectName == "Head") mesh->MaxDrawDistance = 11.f;
            if (mesh->defaultSubobjectName == "Body") mesh->MaxDrawDistance = 22.f;
            if (mesh->defaultSubobjectName == "Removed") mesh->MaxDrawDistance = 33.f;
        }
        world.Spawn(actor);
        snapshot = FWorldSerializer::Save(world);
    }
    std::error_code ec;
    fs::copy_file(argv[2], argv[1], fs::copy_options::overwrite_existing, ec);
    assert(!ec); // The build output is not the loaded image.
    host.Unload();
    luaWorld->Tick(.01f); luaWorld->EndPlay(); luaWorld.reset();
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/FixtureNone.lua"); world.Spawn(actor); world.SetScriptSubsystem(&lua); world.BeginPlay(); assert(luaLogs.back()=="module removed"); world.EndPlay(); }
    assert(!FActorFactory::Has("TestSpinner"));
    for (const auto& type : FWorldSubsystemCollection::Types()) assert(type.name!="FixtureSubsystem");
    {
        std::unique_ptr<UWorld> placeholder(FWorldSerializer::Load(snapshot));
        assert(placeholder && placeholder->GetScene().Actors.size() == 1);
        assert(placeholder->GetScene().Actors[0]->unknownTypeName == "TestSpinner");
        assert(FWorldSerializer::Save(*placeholder).find("Type = TestSpinner") != std::string::npos);
    }
    assert(host.Load(argv[1]));
    { UWorld world; auto* actor=new AActor(); actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/FixtureB.lua"); world.Spawn(actor); world.SetScriptSubsystem(&lua); world.BeginPlay(); assert(luaLogs.back()=="module B"); world.EndPlay(); }
    info=FindClassInfo("FixtureSubsystem", EClassKind::WorldSubsystem);
    auto* recreated=liveWorld.GetSubsystem<UWorldSubsystem>();
    assert(info && recreated);
    void* self=info->fromWorldSubsystem(recreated);
    assert(*reinterpret_cast<std::string*>(static_cast<char*>(self)+info->props[1].offset)==label);
    { std::ifstream log("subsystem-events.log"); std::ostringstream contents; contents << log.rdbuf();
      assert(contents.str().find("init A 1.0") != std::string::npos);
      assert(contents.str().find("end A") != std::string::npos);
      assert(contents.str().find("init B 7.5") != std::string::npos); }
    {
        std::unique_ptr<UWorld> restored(FWorldSerializer::Load(snapshot));
        assert(restored && restored->GetScene().Actors.size() == 1);
        assert(restored->GetScene().Actors[0]->name == "SavedSpinner");
        auto* actor = restored->GetScene().Actors[0];
        assert(std::string(actor->TypeName()) == "TestSpinner" && actor->Components().size() == 5);
        bool head=false, body=false, added=false, removed=false;
        for (const auto& component : actor->Components()) {
            if (component->unknownTypePlaceholder && component->defaultSubobjectName == "Removed") removed=true;
            if (auto* mesh = dynamic_cast<UMeshComponent*>(component.get())) {
                if (mesh->defaultSubobjectName == "Head" && mesh->MaxDrawDistance == 11.f) head=true;
                if (mesh->defaultSubobjectName == "Body" && mesh->MaxDrawDistance == 22.f && actor->mesh == mesh) body=true;
                if (mesh->defaultSubobjectName == "Added" && mesh->MaxDrawDistance == 44.f) added=true;
            }
        }
        assert(head && body && added && removed);
        assert(FWorldSerializer::Save(*restored).find("Subobject = Removed") != std::string::npos);
    }
    { std::unique_ptr<AActor> actor(FActorFactory::Create("TestSpinner")); assert(actor && actor->name == "B"); }
    info=nullptr; recreated=nullptr; self=nullptr;
    host.Unload();
    assert(!FActorFactory::Has("TestSpinner"));
    std::puts("GameModuleHostTest: PASS");
}
