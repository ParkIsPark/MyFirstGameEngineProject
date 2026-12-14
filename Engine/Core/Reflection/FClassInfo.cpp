#include "FClassInfo.h"
#include <unordered_map>
#include <unordered_set>
#include <functional>
namespace {
struct Entry { FClassInfo* info; FModuleHandle owner; };
auto& Table() { static std::unordered_map<std::string, Entry> t; return t; }
}
bool RegisterClassInfo(FClassInfo* info, FModuleHandle owner) {
    if (!info || !info->name || !*info->name) return false;
    return Table().emplace(info->name, Entry{info, owner}).second;
}
void UnregisterClassInfoModule(FModuleHandle owner) {
    if (!owner) return;
    auto& t=Table(); for (auto i=t.begin(); i!=t.end();) if (i->second.owner==owner) i=t.erase(i); else ++i;
}
const FClassInfo* FindClassInfo(const std::string& name) {
    auto i=Table().find(name); return i==Table().end()?nullptr:i->second.info;
}
std::vector<const FPropInfo*> AllProps(const std::string& name) {
    std::vector<const FPropInfo*> result; std::unordered_set<std::string> seen;
    std::function<void(const std::string&)> add = [&](const std::string& n) {
        if (!seen.insert(n).second) return;
        auto c=FindClassInfo(n); if (!c) return;
        if (c->parent && *c->parent) add(c->parent);
        for (const auto& p:c->props) result.push_back(&p);
    }; add(name); return result;
}
void NotifyPropChanged(const FPropInfo& p, void* self) { if (p.onChanged) p.onChanged(self); }
