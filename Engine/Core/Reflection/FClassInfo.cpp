#include "FClassInfo.h"
#include <unordered_map>
#include <unordered_set>
#include <functional>
#include <map>
#include <cstdio>
#include <string_view>
namespace {
struct Entry { FClassInfo* info; FModuleHandle owner; };
using Key = std::pair<EClassKind, std::string>;
auto& Table() { static std::map<Key, Entry> t; return t; }
}
bool RegisterClassInfo(FClassInfo* info, FModuleHandle owner) {
    if (!info || !info->name || !*info->name || (info->kind == EClassKind::Actor ? !info->fromActor : info->kind == EClassKind::Component ? !info->fromComponent : !info->fromWorldSubsystem)) return false;
    static const std::unordered_set<std::string> reserved={"Type","Name","Subobject","Loc","Rot","Scale","Root","Parent","ParentComponent","ParentActorIndex","MeshSlot","PhysicsSlot","LightSlot","Enabled","TickGroup","TickInterval","CustomTimeDilation"};
    for (const auto& prop : info->props) if (!prop.name || reserved.count(prop.name) ||
        std::string_view(prop.name).find("__ReflectedStringV1_")==0 ||
        std::string_view(prop.name).find("__ReflectedStringEncoding")==0) {
        std::fprintf(stderr,"[Reflection] Class %s has reserved property %s\n", info->name, prop.name ? prop.name : "<null>"); return false;
    }
    auto conflicts=[&](const FClassInfo* start) {
        std::unordered_set<std::string> names, visited;
        for(auto* current=start; current;) {
            if(!visited.insert(current->name).second) return true;
            for(const auto& prop:current->props) if((prop.flags & PF_Saved) && !names.insert(prop.name).second) return true;
            if(!current->parent || !*current->parent) break;
            if(info->kind==current->kind && std::string(current->parent)==info->name) current=info;
            else { auto i=Table().find({current->kind,current->parent}); current=i==Table().end()?nullptr:i->second.info; }
        }
        return false;
    };
    if(conflicts(info)) { std::fprintf(stderr,"[Reflection] Class %s has ambiguous saved properties\n",info->name); return false; }
    for(const auto& entry:Table()) if(entry.first.first==info->kind && conflicts(entry.second.info)) {
        std::fprintf(stderr,"[Reflection] Class %s would make saved properties ambiguous in %s\n",info->name,entry.second.info->name); return false;
    }
    auto result=Table().emplace(Key{info->kind, info->name}, Entry{info, owner});
    if (!result.second) std::fprintf(stderr,"[Reflection] Duplicate class %s (existing owner %p, new owner %p)\n",info->name,result.first->second.owner,owner);
    return result.second;
}
void UnregisterClassInfoModule(FModuleHandle owner) {
    if (!owner) return;
    auto& t=Table(); for (auto i=t.begin(); i!=t.end();) if (i->second.owner==owner) i=t.erase(i); else ++i;
}
const FClassInfo* FindClassInfo(const std::string& name, EClassKind kind) {
    auto i=Table().find({kind,name}); return i==Table().end()?nullptr:i->second.info;
}
std::vector<FResolvedProp> ResolveProps(const std::string& name, EClassKind kind) {
    std::vector<FResolvedProp> result; std::unordered_set<std::string> seen;
    std::function<void(const std::string&)> add = [&](const std::string& n) {
        if (!seen.insert(n).second) return;
        auto c=FindClassInfo(n,kind); if (!c) return;
        if (c->parent && *c->parent) add(c->parent);
        for (const auto& p:c->props) result.push_back({c,&p});
    }; add(name); return result;
}
std::vector<const FPropInfo*> AllProps(const std::string& name, EClassKind kind) {
    std::vector<const FPropInfo*> out; for (const auto& r:ResolveProps(name,kind)) out.push_back(r.prop); return out;
}
void DiagnoseReflectionType(const std::string& name, EClassKind kind, const std::type_info& actual) {
    static std::unordered_set<std::string> warned;
    for (const auto& entry : Table()) if (entry.first.first==kind && entry.second.info->cppType && *entry.second.info->cppType==actual) {
        if (name == entry.second.info->name) return;
        const std::string key=std::string(actual.name())+"/"+name;
        if (warned.insert(key).second) std::fprintf(stderr,"[Reflection] Runtime type %s uses TypeName %s; registered as %s\n", actual.name(),name.c_str(),entry.second.info->name);
        return;
    }
}
void ReportReflectionCastFailure(const FClassInfo& info, const std::type_info& actual) {
    static std::unordered_set<std::string> warned;
    const std::string key=std::string(info.cppType ? info.cppType->name() : info.name)+"/"+actual.name();
    if (warned.insert(key).second) std::fprintf(stderr,"[Reflection] Class %s cannot cast runtime type %s; property skipped\n",info.name,actual.name());
}
void NotifyPropChanged(const FPropInfo& p, void* self) { if (p.onChanged) p.onChanged(self); }

void WriteProp(const FPropInfo& p, void* self, const void* value) {
    void* dst=static_cast<char*>(self)+p.offset;
    switch(p.type) {
    case EPropType::Float: *static_cast<float*>(dst)=*static_cast<const float*>(value); break;
    case EPropType::Int: *static_cast<int*>(dst)=*static_cast<const int*>(value); break;
    case EPropType::Bool: *static_cast<bool*>(dst)=*static_cast<const bool*>(value); break;
    case EPropType::Vec3: *static_cast<glm::vec3*>(dst)=*static_cast<const glm::vec3*>(value); break;
    case EPropType::Color: *static_cast<glm::vec4*>(dst)=*static_cast<const glm::vec4*>(value); break;
    case EPropType::String: *static_cast<std::string*>(dst)=*static_cast<const std::string*>(value); break;
    }
    NotifyPropChanged(p,self);
}
bool ResetProp(const FPropInfo& p, void* self) {
    if (!p.reset || !self) return false;
    p.reset(self); NotifyPropChanged(p,self); return true;
}
