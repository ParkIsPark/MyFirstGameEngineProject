#include "FWorldSubsystemCollection.h"
#include "../Core/Reflection/FClassInfo.h"
#include "../Serialization/FIniFile.h"
#include "../Render/RenderingThread.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace {
auto& TypesTable() { static std::vector<FWorldSubsystemType> types; return types; }
auto& Collections() { static std::vector<FWorldSubsystemCollection*> collections; return collections; }
void LogFailure(const std::string& name, const char* phase, const char* message) {
    std::fprintf(stderr, "[WorldSubsystem] %s %s: %s\n", name.c_str(), phase, message);
}
std::string EncodeString(const std::string& value) {
    static const char digits[] = "0123456789ABCDEF";
    std::string result = "@hex:";
    for (unsigned char c : value) { result += digits[c >> 4]; result += digits[c & 15]; }
    return result;
}
std::string DecodeString(const std::string& value) {
    if (value.compare(0,5,"@hex:") != 0 || (value.size()-5)%2) return value;
    auto hex = [](char c) -> int { if(c>='0' && c<='9') return c-'0'; if(c>='A' && c<='F') return c-'A'+10; if(c>='a' && c<='f') return c-'a'+10; return -1; };
    std::string result;
    for(size_t i=5;i<value.size();i+=2) { int a=hex(value[i]), b=hex(value[i+1]); if(a<0 || b<0) return value; result += static_cast<char>((a<<4)|b); }
    return result;
}
template<class Fn> bool Isolate(const std::string& name, const char* phase, Fn fn) {
    try { fn(); return true; }
    catch (const std::exception& e) { LogFailure(name, phase, e.what()); }
    catch (...) { LogFailure(name, phase, "unknown exception"); }
    return false;
}
}
FWorldSubsystemCollection::FWorldSubsystemCollection(UWorld& world) : world_(world) { assert(IsInGameThread()); Collections().push_back(this); }
FWorldSubsystemCollection::~FWorldSubsystemCollection() {
    assert(IsInGameThread());
    Clear(); auto& all = Collections(); all.erase(std::remove(all.begin(),all.end(),this),all.end());
}
void FWorldSubsystemCollection::Register(const char* name, FModuleHandle owner, UWorldSubsystem* (*factory)()) {
    assert(IsInGameThread());
    if (!name || !*name || !factory) throw std::invalid_argument("invalid world subsystem registration");
    auto& types = TypesTable();
    if (std::any_of(types.begin(), types.end(), [&](const auto& t){ return t.name == name; })) throw std::invalid_argument("duplicate world subsystem");
    types.push_back({name,owner,factory});
}
void FWorldSubsystemCollection::UnregisterModule(FModuleHandle owner) {
    assert(IsInGameThread());
    if (!owner) return;
    for (auto* collection : Collections()) collection->RemoveOwner(owner);
    auto& types=TypesTable(); types.erase(std::remove_if(types.begin(),types.end(),[&](const auto& t){ return t.owner==owner; }),types.end());
}
std::vector<FWorldSubsystemType> FWorldSubsystemCollection::Types() { return TypesTable(); }
void FWorldSubsystemCollection::RefreshAll() { assert(IsInGameThread()); for (auto* collection : Collections()) if (collection->initialized_) collection->Populate(); }
void FWorldSubsystemCollection::ApplySettings(const std::string& name, UWorldSubsystem& object) {
    FIniFile ini; if (!ini.LoadFromFile("Config/GameSettings.ini")) return;
    const auto section="Subsystem."+name;
    for (const auto& resolved : ResolveProps(name,EClassKind::WorldSubsystem)) {
        const auto& prop=*resolved.prop;
        if (!(prop.flags & PF_Saved) || !ini.Has(section,prop.name)) continue;
        void* self=resolved.declaring->fromWorldSubsystem(&object); if (!self) continue;
        void* value=static_cast<char*>(self)+prop.offset;
        switch(prop.type) {
        case EPropType::Float: { auto v=ini.GetFloat(section,prop.name,*static_cast<float*>(value)); WriteProp(prop,self,&v); break; }
        case EPropType::Int: { auto v=ini.GetInt(section,prop.name,*static_cast<int*>(value)); WriteProp(prop,self,&v); break; }
        case EPropType::Bool: { auto v=ini.GetBool(section,prop.name,*static_cast<bool*>(value)); WriteProp(prop,self,&v); break; }
        case EPropType::Vec3: { auto v=ini.GetVec3(section,prop.name,*static_cast<glm::vec3*>(value)); WriteProp(prop,self,&v); break; }
        case EPropType::Color: { auto v=*static_cast<glm::vec4*>(value); std::istringstream in(ini.GetString(section,prop.name)); if(in>>v.x>>v.y>>v.z>>v.w) WriteProp(prop,self,&v); break; }
        case EPropType::String: { auto v=DecodeString(ini.GetString(section,prop.name)); WriteProp(prop,self,&v); break; }
        }
    }
}
bool FWorldSubsystemCollection::SaveSettings(const std::string& name, UWorldSubsystem& object) {
    std::error_code ec; std::filesystem::create_directories("Config",ec); if(ec) return false;
    auto path=std::filesystem::absolute("Config/GameSettings.ini",ec); if(ec) return false;
    const auto section="Subsystem."+name;
    for (const auto& resolved : ResolveProps(name,EClassKind::WorldSubsystem)) {
        const auto& prop=*resolved.prop; if (!(prop.flags & PF_Saved)) continue;
        void* self=resolved.declaring->fromWorldSubsystem(&object); if (!self) continue;
        void* v=static_cast<char*>(self)+prop.offset; std::ostringstream out; out<<std::setprecision(9);
        switch(prop.type) {
        case EPropType::Float: out<<*static_cast<float*>(v); break;
        case EPropType::Int: out<<*static_cast<int*>(v); break;
        case EPropType::Bool: out<<(*static_cast<bool*>(v)?"true":"false"); break;
        case EPropType::Vec3: { auto& c=*static_cast<glm::vec3*>(v); out<<c.x<<' '<<c.y<<' '<<c.z; break; }
        case EPropType::Color: { auto& c=*static_cast<glm::vec4*>(v); out<<c.x<<' '<<c.y<<' '<<c.z<<' '<<c.w; break; }
        case EPropType::String: out<<EncodeString(*static_cast<std::string*>(v)); break;
        }
        if (!WritePrivateProfileStringA(section.c_str(),prop.name,out.str().c_str(),path.string().c_str())) return false;
    }
    return true;
}
FWorldSubsystemSettingsSnapshot FWorldSubsystemCollection::SnapshotSettings(const std::string& name, UWorldSubsystem& object) {
    FWorldSubsystemSettingsSnapshot result;
    for (const auto& resolved : ResolveProps(name,EClassKind::WorldSubsystem)) {
        const auto& prop=*resolved.prop; if (!(prop.flags & PF_Saved)) continue;
        void* self=resolved.declaring->fromWorldSubsystem(&object); if (!self) continue;
        const void* value=static_cast<const char*>(self)+prop.offset;
        switch (prop.type) {
        case EPropType::Float: result.push_back({prop.name,prop.type,*static_cast<const float*>(value)}); break;
        case EPropType::Int: result.push_back({prop.name,prop.type,*static_cast<const int*>(value)}); break;
        case EPropType::Bool: result.push_back({prop.name,prop.type,*static_cast<const bool*>(value)}); break;
        case EPropType::Vec3: result.push_back({prop.name,prop.type,*static_cast<const glm::vec3*>(value)}); break;
        case EPropType::Color: result.push_back({prop.name,prop.type,*static_cast<const glm::vec4*>(value)}); break;
        case EPropType::String: result.push_back({prop.name,prop.type,*static_cast<const std::string*>(value)}); break;
        }
    }
    return result;
}
bool FWorldSubsystemCollection::RestoreSettings(const std::string& name, UWorldSubsystem& object, const FWorldSubsystemSettingsSnapshot& snapshot) {
    const auto props=ResolveProps(name,EClassKind::WorldSubsystem); bool complete=true;
    for (const auto& saved : snapshot) {
        const auto found=std::find_if(props.begin(),props.end(),[&](const auto& p) { return p.prop->name==saved.name && p.prop->type==saved.type && (p.prop->flags & PF_Saved); });
        if (found==props.end()) { complete=false; continue; }
        void* self=found->declaring->fromWorldSubsystem(&object); if (!self || saved.value.index()!=static_cast<size_t>(saved.type)) { complete=false; continue; }
        std::visit([&](const auto& value) { WriteProp(*found->prop,self,&value); }, saved.value);
    }
    return complete;
}
void FWorldSubsystemCollection::Initialize(EWorldKind kind) {
    if (initialized_) return;
    initialized_ = true;
    kind_ = kind;
    Populate();
}
void FWorldSubsystemCollection::Populate() {
    auto types = TypesTable();
    std::stable_partition(types.begin(), types.end(), [](const auto& type) { return type.owner == nullptr; });
    for (const auto& type : types) {
        if (std::find(names_.begin(), names_.end(), type.name) != names_.end()) continue;
        if (std::any_of(rejected_.begin(), rejected_.end(), [&](const auto& rejected) { return rejected.name == type.name && rejected.owner == type.owner && rejected.create == type.create; })) continue;
        std::unique_ptr<UWorldSubsystem> instance;
        if (!Isolate(type.name,"construct",[&]{ instance.reset(type.create()); })) { rejected_.push_back(type); continue; }
        if (!instance) { LogFailure(type.name,"construct","null instance"); rejected_.push_back(type); continue; }
        bool create=false;
        if (!Isolate(type.name,"ShouldCreateSubsystem",[&]{ create=instance->ShouldCreateSubsystem(kind_); }) || !create) { rejected_.push_back(type); continue; }
        instance->World=&world_;
        if (auto* tickable=dynamic_cast<UTickableWorldSubsystem*>(instance.get())) tickable->collectionManaged_=true;
        if (!Isolate(type.name,"Initialize",[&]{ ApplySettings(type.name,*instance); instance->Initialize(world_); })) { rejected_.push_back(type); continue; }
        owners_.push_back(type.owner); names_.push_back(type.name); tickEnabled_.push_back(true); instances_.push_back(std::move(instance));
    }
}
void FWorldSubsystemCollection::BeginPlay() { for(size_t i=0;i<instances_.size();++i) Isolate(names_[i],"OnWorldBeginPlay",[&]{ instances_[i]->OnWorldBeginPlay(); }); }
void FWorldSubsystemCollection::Tick(float dt) {
    for(size_t i=0;i<instances_.size();++i) if(tickEnabled_[i]) if(auto* tick=dynamic_cast<UTickableWorldSubsystem*>(instances_[i].get())) {
        if (!Isolate(names_[i],"Tick",[&]{ tick->Tick(dt); })) tickEnabled_[i]=false;
    }
}
void FWorldSubsystemCollection::RemoveOwner(FModuleHandle owner) noexcept {
    rejected_.erase(std::remove_if(rejected_.begin(), rejected_.end(), [owner](const auto& type) { return type.owner == owner; }), rejected_.end());
    for(size_t i=instances_.size(); i-->0;) if(owners_[i]==owner) {
        Isolate(names_[i],"Deinitialize",[&]{ instances_[i]->Deinitialize(); });
        instances_.erase(instances_.begin()+i); names_.erase(names_.begin()+i); owners_.erase(owners_.begin()+i); tickEnabled_.erase(tickEnabled_.begin()+i);
    }
}
void FWorldSubsystemCollection::Clear() noexcept {
    while(!instances_.empty()) {
        const auto i=instances_.size()-1;
        Isolate(names_[i],"Deinitialize",[&]{ instances_[i]->Deinitialize(); });
        instances_.pop_back(); names_.pop_back(); owners_.pop_back(); tickEnabled_.pop_back();
    }
    initialized_ = false;
    rejected_.clear();
}
UWorldSubsystem* FWorldSubsystemCollection::Find(const std::type_info& type) const {
    for(const auto& instance : instances_) if(typeid(*instance)==type) return instance.get(); return nullptr;
}
