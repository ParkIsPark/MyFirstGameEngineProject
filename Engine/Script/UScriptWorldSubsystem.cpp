#include "UScriptWorldSubsystem.h"
#include "UScriptSubsystem.h"
#include "FLuaActorHandle.h"
#include "FScriptPath.h"
#include "../Framework/FWorldSubsystemCollection.h"
#include "../Serialization/FIniFile.h"
#include "../World/UWorld.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace {
std::string Trim(std::string s) {
    auto space=[](unsigned char c) { return std::isspace(c)!=0; };
    s.erase(s.begin(),std::find_if_not(s.begin(),s.end(),space));
    s.erase(std::find_if_not(s.rbegin(),s.rend(),space).base(),s.end());
    return s;
}
std::string Lower(std::string s) {
    std::transform(s.begin(),s.end(),s.begin(),[](unsigned char c){ return static_cast<char>(std::tolower(c)); }); return s;
}
}
UScriptWorldSubsystem::~UScriptWorldSubsystem() { Deinitialize(); }
void RegisterScriptWorldSubsystem() {
    static const bool registered=[] {
        FWorldSubsystemCollection::Register("ScriptWorldSubsystem", nullptr, []() -> UWorldSubsystem* { return new UScriptWorldSubsystem(); });
        return true;
    }();
    (void)registered;
}
std::vector<std::string> UScriptWorldSubsystem::LoadSettings() {
    FIniFile ini; std::vector<std::string> result;
    if (!ini.LoadFromFile("Config/GameSettings.ini")) return result;
    std::istringstream input(ini.GetString("ScriptSubsystems","Scripts")); std::string item;
    while (std::getline(input,item,';')) { item=Trim(item); if (!item.empty()) result.push_back(item); }
    return result;
}
bool UScriptWorldSubsystem::NormalizeEntry(const std::string& value, std::string& normalized, std::string& error) {
    normalized.clear(); error.clear();
    try {
        if (value.find_first_of(";#\r\n")!=std::string::npos) throw std::invalid_argument("script path contains an INI separator");
        const auto relative=std::filesystem::u8path(value);
        if (relative.has_root_path()) throw std::invalid_argument("script path must be relative to Content");
        const auto project=NormalizeScriptProjectPath(std::filesystem::path("Content") / relative);
        if (Lower(project.extension().u8string())!=".lua") throw std::invalid_argument("script must have a .lua extension");
        normalized=project.lexically_relative("Content").generic_u8string();
        return true;
    } catch (const std::exception& e) { error=e.what(); return false; }
    catch (...) { error="invalid script path"; return false; }
}
bool UScriptWorldSubsystem::SaveSettings(const std::vector<std::string>& paths, bool locked, std::string& error) {
    namespace fs=std::filesystem;
    error.clear();
    if (locked) { error="Script subsystem settings are locked during Play."; return false; }
    std::string joined;
    for (const auto& path : paths) {
        std::string normalized;
        if (!NormalizeEntry(path,normalized,error)) return false;
        if (!joined.empty()) joined+=';'; joined+=normalized;
    }
    std::error_code ec; const fs::path file=fs::absolute("Config/GameSettings.ini",ec);
    if (ec) { error="Could not resolve Game settings path."; return false; }
    std::vector<std::string> lines; std::ifstream input(file,std::ios::binary);
    if (input) { std::string line; while (std::getline(input,line)) { if (!line.empty() && line.back()=='\r') line.pop_back(); lines.push_back(line); } if(input.bad()) { error="Could not read Game settings."; return false; } }
    else if (fs::exists(file,ec) || ec) { error="Could not read Game settings."; return false; }
    input.close();
    bool foundSection=false, foundKey=false; std::string section; size_t insertAt=lines.size();
    for(size_t i=0;i<lines.size();++i) {
        const auto hash=lines[i].find('#'); const auto text=Trim(lines[i].substr(0,hash));
        if (text.size()>1 && text.front()=='[' && text.back()==']') {
            if(section=="scriptsubsystems") insertAt=i;
            section=Lower(Trim(text.substr(1,text.size()-2)));
            if(section=="scriptsubsystems") { foundSection=true; insertAt=lines.size(); }
        } else if(section=="scriptsubsystems") {
            const auto eq=text.find('=');
            if(eq!=std::string::npos && Lower(Trim(text.substr(0,eq)))=="scripts") { lines[i]="Scripts = "+joined; foundKey=true; }
        }
    }
    if(!foundSection) { lines.push_back("[ScriptSubsystems]"); insertAt=lines.size(); }
    if(!foundKey) lines.insert(lines.begin()+insertAt,"Scripts = "+joined);
    fs::create_directories(file.parent_path(),ec); if(ec) { error="Could not create Config directory."; return false; }
    static std::atomic<unsigned> sequence{0};
    const auto temp=file.parent_path() / (L"GameSettings.ini.tmp-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(++sequence));
    { std::ofstream output(temp,std::ios::binary | std::ios::trunc); for(const auto& line : lines) output<<line<<'\n'; output.close();
      if(!output) { fs::remove(temp,ec); error="Could not write Game settings."; return false; } }
    if(!MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { fs::remove(temp,ec); error="Could not replace Game settings."; return false; }
    return true;
}
void UScriptWorldSubsystem::Initialize(UWorld& world) {
    UWorldSubsystem::Initialize(world);
    auto* scripts=world.GetScriptSubsystem();
    for (const auto& path : LoadSettings()) {
        std::string normalized,error;
        if (!NormalizeEntry(path,normalized,error)) { std::fprintf(stderr,"[ScriptSubsystem] Path=\"%s\" Phase=load: %s\n",path.c_str(),error.c_str()); continue; }
        if (!scripts) { std::fprintf(stderr,"[ScriptSubsystem] Path=\"%s\" Phase=load: Lua service unavailable\n",path.c_str()); continue; }
        const auto source=std::filesystem::path("Content") / std::filesystem::u8path(normalized);
        auto instance=scripts->CreateWorldScriptInstance(source, world.RenderHistoryId);
        FEntry entry; entry.path=source;
        if (instance && instance->BeginPlay()) entry.instance=std::move(instance);
        else { auto failed=instance ? instance->Asset() : scripts->CachedScriptAsset(source); if(failed) entry.failedReloadHash=failed->contentHash; }
        entries_.push_back(std::move(entry));
    }
}
void UScriptWorldSubsystem::Tick(float dt) {
    for(auto& entry : entries_) {
        auto* world=GetWorld();
        if (world && world->IsPIE() && (entry.reloadPoll+=dt)>=.25f) {
            entry.reloadPoll=0;
            auto* scripts=world->GetScriptSubsystem();
            if(scripts) {
                const auto epoch=scripts->RefreshRequireWorld(world->RenderHistoryId);
                auto asset=scripts->RefreshScriptAsset(entry.path);
                if(asset && (!entry.instance || asset!=entry.instance->Asset() || epoch!=entry.requireEpoch) && (asset->contentHash!=entry.failedReloadHash || epoch!=entry.failedReloadEpoch)) {
                    auto replacement=scripts->CreateWorldScriptInstance(asset->projectRelativePath,world->RenderHistoryId);
                    if(replacement) {
                        if(entry.instance) entry.instance->EndPlay(); entry.instance=std::move(replacement); entry.tickFailed=false; entry.failedReloadHash=0; entry.requireEpoch=epoch;
                        if(entry.instance->BeginPlay()) entry.instance->OnStart(); else { entry.failedReloadHash=asset->contentHash; entry.failedReloadEpoch=epoch; entry.instance.reset(); }
                    } else { entry.failedReloadHash=asset->contentHash; entry.failedReloadEpoch=epoch; }
                }
            }
        }
        if(!entry.instance) continue;
        if(entry.tickFailed) entry.instance->AdvanceTimers(dt); else if(!entry.instance->Tick(dt)) entry.tickFailed=true;
    }
}
void UScriptWorldSubsystem::OnWorldBeginPlay() {
    for (auto& entry : entries_) if(entry.instance) entry.instance->OnStart();
}
void UScriptWorldSubsystem::OnLevelLoaded() {
    for (auto& entry : entries_) if(entry.instance) entry.instance->OnLevelLoaded();
}
void UScriptWorldSubsystem::OnActorSpawned(AActor& actor) {
    const auto handle = MakeLuaActorHandle(actor);
    const std::function<void(lua_State*)> push = [handle](lua_State* state) { PushLuaActorHandle(state, handle); };
    for (auto& entry : entries_) if(entry.instance) entry.instance->OnActorSpawned(push);
}
void UScriptWorldSubsystem::OnActorDestroyed(AActor& actor) {
    const auto handle = MakeLuaActorHandle(actor);
    const std::function<void(lua_State*)> push = [handle](lua_State* state) { PushLuaActorHandle(state, handle); };
    for (auto& entry : entries_) if(entry.instance) entry.instance->OnActorDestroyed(push);
}
void UScriptWorldSubsystem::Deinitialize() {
    for(size_t i=entries_.size();i-->0;) if(entries_[i].instance) entries_[i].instance->EndPlay();
    entries_.clear(); UWorldSubsystem::Deinitialize();
}
