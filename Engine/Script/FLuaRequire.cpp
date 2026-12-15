#include "FLuaRequire.h"
#include "FLuaScriptCache.h"
#include "FLuaScriptInstance.h"
#include "LuaInclude.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::atomic<std::uint64_t> nextSession{1};
struct Session;
std::map<std::uint64_t, Session*>& Sessions() { static std::map<std::uint64_t, Session*> value; return value; }
std::map<std::uint64_t, Session*>& OwnerSessions() { static std::map<std::uint64_t, Session*> value; return value; }
struct Entry { bool loading = true; int reference = LUA_NOREF; std::shared_ptr<const FLuaScriptAsset> asset; };
using WatchMap=std::map<std::filesystem::path,std::shared_ptr<const FLuaScriptAsset>>;
struct Session { FLuaScriptCache* cache; lua_State* registry; int environment; std::uint64_t owner=0; int services=LUA_NOREF; WatchMap* watches=nullptr; std::map<std::filesystem::path,std::pair<bool,FLuaSourceRevision>>* inspectionProbes=nullptr; std::map<std::string,Entry> modules; };
struct Call { const FLuaScriptAsset* asset; std::uint64_t session; int reference = LUA_NOREF; };
int ReadOnlyModuleService(lua_State* L) { return luaL_error(L,"module services are read-only"); }
void PushActiveService(lua_State* L,int key) {
    key=lua_absindex(L,key); auto found=OwnerSessions().find(CurrentLuaExecutionOwner());
    if(found==OwnerSessions().end()) { lua_pushnil(L); return; }
    lua_rawgeti(L,LUA_REGISTRYINDEX,found->second->services); lua_pushvalue(L,key); lua_rawget(L,-2);
    const bool allowed=lua_toboolean(L,-1)!=0; lua_pop(L,2); if(!allowed) { lua_pushnil(L); return; }
    lua_rawgeti(L,LUA_REGISTRYINDEX,found->second->environment); lua_pushvalue(L,key); lua_gettable(L,-2); lua_remove(L,-2);
}
int ForwardedCallDone(lua_State* L,int,lua_KContext) { return lua_gettop(L); }
void PushPathValue(lua_State* L,int path) {
    path=lua_absindex(L,path); const auto count=lua_rawlen(L,path);
    lua_rawgeti(L,path,1); PushActiveService(L,-1); lua_remove(L,-2);
    for(size_t i=2;i<=count;++i) {
        if(!lua_istable(L,-1)) { lua_pop(L,1); lua_pushnil(L); return; }
        lua_rawgeti(L,path,static_cast<lua_Integer>(i)); lua_gettable(L,-2); lua_remove(L,-2);
    }
}
void PushChildPath(lua_State* L,int path,int key) {
    path=lua_absindex(L,path); key=lua_absindex(L,key); const auto count=lua_rawlen(L,path); lua_createtable(L,static_cast<int>(count+1),0);
    for(size_t i=1;i<=count;++i) { lua_rawgeti(L,path,static_cast<lua_Integer>(i)); lua_rawseti(L,-2,static_cast<lua_Integer>(i)); }
    lua_pushvalue(L,key); lua_rawseti(L,-2,static_cast<lua_Integer>(count+1));
}
int CallModuleFunction(lua_State* L) {
    const int n=lua_gettop(L); PushPathValue(L,lua_upvalueindex(1));
    if(!lua_isfunction(L,-1)) return luaL_error(L,"module function is unavailable");
    lua_insert(L,1); lua_callk(L,n,LUA_MULTRET,0,ForwardedCallDone); return lua_gettop(L);
}
int CallModuleService(lua_State* L) {
    const int n=lua_gettop(L); PushPathValue(L,lua_upvalueindex(1));
    if(lua_isnil(L,-1)) return luaL_error(L,"module service is unavailable");
    lua_insert(L,1); lua_remove(L,2); lua_callk(L,n-1,LUA_MULTRET,0,ForwardedCallDone); return lua_gettop(L);
}
int ModuleServiceIndex(lua_State* L);
int ModuleServiceNext(lua_State* L);
int ModuleServicePairs(lua_State* L) { lua_pushvalue(L,lua_upvalueindex(1)); lua_pushcclosure(L,ModuleServiceNext,1); lua_pushnil(L); lua_pushnil(L); return 3; }
int ModuleServiceLength(lua_State* L) { PushPathValue(L,lua_upvalueindex(1)); if(!lua_istable(L,-1)) return luaL_error(L,"module service is unavailable"); lua_len(L,-1); return 1; }
void WrapPathValue(lua_State* L,int path) {
    path=lua_absindex(L,path);
    if(lua_isfunction(L,-1)) { lua_pop(L,1); lua_pushvalue(L,path); lua_pushcclosure(L,CallModuleFunction,1); }
    else if(lua_istable(L,-1)) {
        const int target=lua_gettop(L); lua_newtable(L); lua_newtable(L);
        lua_pushvalue(L,path); lua_newtable(L); lua_pushcclosure(L,ModuleServiceIndex,2); lua_setfield(L,-2,"__index");
        lua_pushvalue(L,path); lua_pushcclosure(L,ModuleServicePairs,1); lua_setfield(L,-2,"__pairs");
        lua_pushvalue(L,path); lua_pushcclosure(L,ModuleServiceLength,1); lua_setfield(L,-2,"__len");
        lua_pushcfunction(L,ReadOnlyModuleService); lua_setfield(L,-2,"__newindex");
        lua_pushboolean(L,0); lua_setfield(L,-2,"__metatable"); lua_pushboolean(L,1); lua_setfield(L,-2,"__rawset_locked");
        if(lua_getmetatable(L,target)) { lua_getfield(L,-1,"__call"); const bool callable=lua_isfunction(L,-1); lua_pop(L,2); if(callable) { lua_pushvalue(L,path); lua_pushcclosure(L,CallModuleService,1); lua_setfield(L,-2,"__call"); } }
        lua_setmetatable(L,-2);
    }
}
int ModuleServiceIndex(lua_State* L) {
    const char* key=lua_type(L,2)==LUA_TSTRING?lua_tostring(L,2):nullptr;
    if(lua_isnil(L,2) || (key && key[0]=='_' && key[1]=='_')) { lua_pushnil(L); return 1; }
    lua_pushvalue(L,2); lua_rawget(L,lua_upvalueindex(2));
    if(!lua_isnil(L,-1)) {
        PushPathValue(L,lua_upvalueindex(1));
        if(lua_istable(L,-1)) { lua_pushvalue(L,2); lua_gettable(L,-2); lua_remove(L,-2); }
        else { lua_pop(L,1); lua_pushnil(L); }
        const bool reusable=lua_type(L,-1)==lua_type(L,-2) && (lua_istable(L,-1) || lua_isfunction(L,-1)); lua_pop(L,1);
        if(reusable) return 1;
    }
    lua_pop(L,1); PushChildPath(L,lua_upvalueindex(1),2); const int path=lua_gettop(L); PushPathValue(L,path); WrapPathValue(L,path);
    if(lua_istable(L,-1) || lua_isfunction(L,-1)) { lua_pushvalue(L,2); lua_pushvalue(L,-2); lua_rawset(L,lua_upvalueindex(2)); }
    return 1;
}
int ModuleServiceNext(lua_State* L) {
    PushPathValue(L,lua_upvalueindex(1)); if(!lua_istable(L,-1)) return luaL_error(L,"module service is unavailable");
    lua_pushvalue(L,2);
    while(lua_next(L,-2)) {
        const char* key=lua_type(L,-2)==LUA_TSTRING?lua_tostring(L,-2):nullptr;
        if(!(key && key[0]=='_' && key[1]=='_')) break; lua_pop(L,1);
    }
    if(lua_gettop(L)<4) return 0;
    const int key=lua_gettop(L)-1, value=lua_gettop(L); PushChildPath(L,lua_upvalueindex(1),key); const int path=lua_gettop(L);
    lua_pushvalue(L,value); WrapPathValue(L,path); lua_pushvalue(L,key); lua_insert(L,-2); return 2;
}
int ModuleIndex(lua_State* L) {
    const char* key=lua_type(L,2)==LUA_TSTRING?lua_tostring(L,2):nullptr;
    if(!key || !std::strcmp(key,"self") || !std::strcmp(key,"_G")) { lua_pushnil(L); return 1; }
    lua_pushvalue(L,2); lua_rawget(L,lua_upvalueindex(1)); PushActiveService(L,2);
    const bool reusable=lua_type(L,-1)==lua_type(L,-2) && (lua_istable(L,-1) || lua_isfunction(L,-1));
    if(reusable) { lua_pop(L,1); return 1; }
    lua_remove(L,-2);
    if(!lua_istable(L,-1) && !lua_isfunction(L,-1)) return 1;
    const int value=lua_gettop(L); lua_createtable(L,1,0); const int path=lua_gettop(L); lua_pushvalue(L,2); lua_rawseti(L,path,1);
    lua_pushvalue(L,value); WrapPathValue(L,path);
    lua_pushvalue(L,2); lua_pushvalue(L,-2); lua_rawset(L,lua_upvalueindex(1)); return 1;
}
void CopyKeys(lua_State* L,int source,int target) {
    source=lua_absindex(L,source); target=lua_absindex(L,target); lua_pushnil(L);
    while(lua_next(L,source)) { if(lua_type(L,-2)==LUA_TSTRING) { lua_pushvalue(L,-2); lua_pushboolean(L,1); lua_rawset(L,target); } lua_pop(L,1); }
}
int Execute(lua_State* L) {
    auto* call=static_cast<Call*>(lua_touserdata(L,1));
    const auto& bytes=call->asset->compiledChunk;
    if(luaL_loadbufferx(L,reinterpret_cast<const char*>(bytes.data()),bytes.size(),"required module","b")!=LUA_OK) return lua_error(L);
    lua_newtable(L); const int environment=lua_gettop(L);
    lua_pushvalue(L,environment); lua_setfield(L,environment,"_G");
    lua_newtable(L); lua_newtable(L); lua_pushcclosure(L,ModuleIndex,1); lua_setfield(L,-2,"__index");
    lua_pushboolean(L,0); lua_setfield(L,-2,"__metatable"); lua_setmetatable(L,environment);
    if(!lua_setupvalue(L,-2,1)) return luaL_error(L,"module has no environment");
    lua_call(L,0,1);
    if(lua_isnil(L,-1)) { lua_pop(L,1); lua_pushboolean(L,1); }
    lua_pushvalue(L,-1); call->reference=luaL_ref(L,LUA_REGISTRYINDEX);
    return 1;
}
int RequireImpl(lua_State* L, char* error, size_t errorSize) noexcept {
    try {
        const auto id=static_cast<std::uint64_t>(lua_tointeger(L,lua_upvalueindex(1)));
        auto found=Sessions().find(id); if(found==Sessions().end()) throw std::runtime_error("require session ended");
        auto& session=*found->second;
        if(lua_type(L,1)!=LUA_TSTRING) throw std::runtime_error("require expects a module name");
        size_t size=0; const char* input=lua_tolstring(L,1,&size); if(size>1024) throw std::runtime_error("module name is too long"); std::string name(input,size), path="Content/Scripts/";
        bool component=false;
        for(unsigned char c:name) {
            if(c=='.') { if(!component) throw std::runtime_error("invalid module name"); path+='/'; component=false; }
            else { if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_')) throw std::runtime_error("invalid module name"); path+=static_cast<char>(c); component=true; }
        }
        if(!component) throw std::runtime_error("invalid module name"); path+=".lua";
        auto cached=session.modules.find(name);
        if(cached!=session.modules.end()) {
            if(cached->second.loading) throw std::runtime_error("require cycle: "+name);
            lua_rawgeti(L,LUA_REGISTRYINDEX,cached->second.reference); return 1;
        }
        std::shared_ptr<const FLuaScriptAsset> asset;
        try { asset=session.cache->Load(path); } catch(...) {
            (*session.watches)[path]={};
            if(session.inspectionProbes) { bool existed=false; FLuaSourceRevision revision{}; if(session.cache->LastAttempt(path,existed,revision)) (*session.inspectionProbes)[path]={existed,revision}; }
            throw;
        }
        if(session.inspectionProbes) (*session.inspectionProbes)[path]={true,asset->revision};
        session.modules.emplace(name,Entry{});
        Call call{asset.get(),id};
        lua_pushcfunction(L,Execute); lua_pushlightuserdata(L,&call);
        const int result=lua_pcall(L,1,1,0);
        if(result!=LUA_OK) {
            const char* detail=lua_tostring(L,-1); std::snprintf(error,errorSize,"require '%s': %s",name.c_str(),detail?detail:"module error");
            lua_pop(L,1); session.modules.erase(name); (*session.watches)[path]=asset; return -1;
        }
        auto& entry=session.modules.at(name); entry.reference=call.reference; entry.loading=false; entry.asset=std::move(asset);
        (*session.watches)[path]=entry.asset;
        return 1;
    } catch(const std::exception& e) { std::snprintf(error,errorSize,"require: %s",e.what()); }
      catch(...) { std::snprintf(error,errorSize,"require: unknown error"); }
    return -1;
}
int Require(lua_State* L) { char error[2048]={}; const int result=RequireImpl(L,error,sizeof(error)); if(result<0) return luaL_error(L,"%s",error); return result; }
}
struct FLuaRequire::Impl {
    lua_State* registry; FLuaScriptCache& cache;
    struct Owner { std::uint64_t id; std::unique_ptr<Session> session; };
    std::map<std::pair<std::uint64_t,std::uint64_t>,Owner> owners;
    std::map<std::uint64_t,std::uint64_t> epochs;
    std::map<std::uint64_t,WatchMap> watches;
    std::map<std::filesystem::path, std::pair<bool, FLuaSourceRevision>> inspectionProbes;
    void Cleanup(Owner& owner) noexcept {
        auto& s=*owner.session; Sessions().erase(owner.id); OwnerSessions().erase(s.owner);
        for(auto& module:s.modules) if(!module.second.loading) luaL_unref(registry,LUA_REGISTRYINDEX,module.second.reference);
        luaL_unref(registry,LUA_REGISTRYINDEX,s.environment); luaL_unref(registry,LUA_REGISTRYINDEX,s.services);
    }
    void Erase(decltype(owners)::iterator it) noexcept { Cleanup(it->second); owners.erase(it); }
};
FLuaRequire::FLuaRequire(lua_State*,lua_State* registry,FLuaScriptCache& cache):impl_(new Impl{registry,cache,{},{},{},{}}) {}
FLuaRequire::~FLuaRequire() { while(!impl_->owners.empty()) impl_->Erase(impl_->owners.begin()); }
void FLuaRequire::Install(lua_State* L,int environment,std::uint64_t world,std::uint64_t owner) {
    const auto key=std::make_pair(world,owner); auto it=impl_->owners.find(key);
    if(it==impl_->owners.end()) {
        lua_pushvalue(L,environment); const int ref=luaL_ref(L,LUA_REGISTRYINDEX);
        lua_newtable(L); const int services=lua_gettop(L); CopyKeys(L,environment,services); lua_pushboolean(L,1); lua_setfield(L,services,"require");
        if(lua_getmetatable(L,environment)) { lua_getfield(L,-1,"__index"); if(lua_istable(L,-1)) CopyKeys(L,-1,services); lua_pop(L,2); }
        const int serviceRef=luaL_ref(L,LUA_REGISTRYINDEX);
        auto session=std::make_unique<Session>(); session->cache=&impl_->cache; session->registry=impl_->registry; session->environment=ref; session->owner=owner; session->services=serviceRef; session->watches=&impl_->watches[world]; if(world==0) session->inspectionProbes=&impl_->inspectionProbes;
        const auto id=nextSession.fetch_add(1); auto result=impl_->owners.emplace(key,Impl::Owner{id,std::move(session)}); it=result.first; Sessions().emplace(id,it->second.session.get()); OwnerSessions().emplace(owner,it->second.session.get());
    }
    lua_pushinteger(L,static_cast<lua_Integer>(it->second.id)); lua_pushcclosure(L,Require,1); lua_setfield(L,environment,"require");
}
void FLuaRequire::ClearWorld(std::uint64_t world) noexcept {
    for(auto i=impl_->owners.begin();i!=impl_->owners.end();) {
        if(i->first.first==world) { auto doomed=i++; impl_->Erase(doomed); } else ++i;
    }
    impl_->epochs.erase(world); impl_->watches.erase(world);
}
std::uint64_t FLuaRequire::Epoch(std::uint64_t world) const noexcept { auto i=impl_->epochs.find(world); return i==impl_->epochs.end()?0:i->second; }
std::uint64_t FLuaRequire::ProbeInspectionWorld() {
    bool changed=false;
    for (const auto& watch:impl_->watches[0]) {
        FLuaSourceRevision revision{}; const bool valid=impl_->cache.Probe(watch.first,revision);
        auto initial=watch.second ? std::make_pair(true,watch.second->revision) : std::make_pair(valid,revision);
        auto inserted=impl_->inspectionProbes.emplace(watch.first,initial);
        auto& previous=inserted.first->second;
        if(previous.first!=valid || (valid && previous.second!=revision)) { previous={valid,revision}; changed=true; }
    }
    if(changed) ++impl_->epochs[0];
    return Epoch(0);
}
std::uint64_t FLuaRequire::RefreshWorld(std::uint64_t world) {
    bool changed=false;
    std::map<std::filesystem::path,std::vector<Entry*>> paths;
    for(auto& owner:impl_->owners) if(owner.first.first==world)
        for(auto& module:owner.second.session->modules) if(module.second.asset) paths[module.second.asset->projectRelativePath].push_back(&module.second);
    auto& watches=impl_->watches[world]; for(const auto& watch:watches) paths[watch.first];
    for(auto& path:paths) {
        try {
            auto fresh=impl_->cache.Refresh(path.first); if(!fresh) continue;
            for(auto* entry:path.second) { if(fresh->contentHash!=entry->asset->contentHash) changed=true; entry->asset=fresh; }
            auto watch=watches.find(path.first);
            if(watch!=watches.end() && (!watch->second || watch->second->contentHash!=fresh->contentHash)) { changed=true; watches.erase(watch); }
        } catch(const std::exception& e) { std::fprintf(stderr,"[Lua require reload] %s\n",e.what()); }
    }
    if(changed) ++impl_->epochs[world];
    return Epoch(world);
}
void FLuaRequire::ClearOwner(std::uint64_t owner) noexcept {
    for(auto i=impl_->owners.begin();i!=impl_->owners.end();) {
        if(i->first.second==owner) { auto doomed=i++; impl_->Erase(doomed); } else ++i;
    }
}
