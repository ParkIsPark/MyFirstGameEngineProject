#include "FLuaRequire.h"
#include "FLuaScriptCache.h"
#include "LuaInclude.h"
#include <atomic>
#include <cstdio>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::atomic<std::uint64_t> nextSession{1};
struct Session;
std::map<std::uint64_t, Session*>& Sessions() { static std::map<std::uint64_t, Session*> value; return value; }
struct Entry { bool loading = true; int reference = LUA_NOREF; std::shared_ptr<const FLuaScriptAsset> asset; };
struct Session { FLuaScriptCache* cache; lua_State* registry; int environment; std::map<std::string,Entry> modules; };
struct Call { const FLuaScriptAsset* asset; int environment; int reference = LUA_NOREF; };
int Execute(lua_State* L) {
    auto* call=static_cast<Call*>(lua_touserdata(L,1));
    const auto& bytes=call->asset->compiledChunk;
    if(luaL_loadbufferx(L,reinterpret_cast<const char*>(bytes.data()),bytes.size(),"required module","b")!=LUA_OK) return lua_error(L);
    lua_rawgeti(L,LUA_REGISTRYINDEX,call->environment);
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
        size_t size=0; const char* input=lua_tolstring(L,1,&size); std::string name(input,size), path="Content/Scripts/";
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
        auto asset=session.cache->Load(path);
        session.modules.emplace(name,Entry{});
        Call call{asset.get(),session.environment};
        lua_pushcfunction(L,Execute); lua_pushlightuserdata(L,&call);
        const int result=lua_pcall(L,1,1,0);
        if(result!=LUA_OK) {
            const char* detail=lua_tostring(L,-1); std::snprintf(error,errorSize,"require '%s': %s",name.c_str(),detail?detail:"module error");
            lua_pop(L,1); session.modules.erase(name); return -1;
        }
        auto& entry=session.modules.at(name); entry.reference=call.reference; entry.loading=false; entry.asset=std::move(asset); return 1;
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
    std::vector<std::pair<std::uint64_t,Owner>> retired;
    std::map<std::uint64_t,std::uint64_t> epochs;
    void Cleanup(Owner& owner) noexcept {
        auto& s=*owner.session; Sessions().erase(owner.id);
        for(auto& module:s.modules) if(!module.second.loading) luaL_unref(registry,LUA_REGISTRYINDEX,module.second.reference);
        luaL_unref(registry,LUA_REGISTRYINDEX,s.environment);
    }
    void Erase(decltype(owners)::iterator it) noexcept { Cleanup(it->second); owners.erase(it); }
};
FLuaRequire::FLuaRequire(lua_State*,lua_State* registry,FLuaScriptCache& cache):impl_(new Impl{registry,cache,{},{},{}}) {}
FLuaRequire::~FLuaRequire() { while(!impl_->owners.empty()) impl_->Erase(impl_->owners.begin()); for(auto& value:impl_->retired) impl_->Cleanup(value.second); }
void FLuaRequire::Install(lua_State* L,int environment,std::uint64_t world,std::uint64_t owner) {
    const auto key=std::make_pair(world,world?0:owner); auto it=impl_->owners.find(key);
    if(it==impl_->owners.end()) {
        lua_pushvalue(L,environment); const int ref=luaL_ref(L,LUA_REGISTRYINDEX);
        auto session=std::make_unique<Session>(); session->cache=&impl_->cache; session->registry=impl_->registry; session->environment=ref;
        const auto id=nextSession.fetch_add(1); auto result=impl_->owners.emplace(key,Impl::Owner{id,std::move(session)}); it=result.first; Sessions().emplace(id,it->second.session.get());
    }
    lua_pushinteger(L,static_cast<lua_Integer>(it->second.id)); lua_pushcclosure(L,Require,1); lua_setfield(L,environment,"require");
}
void FLuaRequire::ClearWorld(std::uint64_t world) noexcept {
    auto it=impl_->owners.find({world,0}); if(it!=impl_->owners.end()) impl_->Erase(it);
    for(auto i=impl_->retired.begin();i!=impl_->retired.end();) { if(i->first==world) { impl_->Cleanup(i->second); i=impl_->retired.erase(i); } else ++i; }
    impl_->epochs.erase(world);
}
std::uint64_t FLuaRequire::Epoch(std::uint64_t world) const noexcept { auto i=impl_->epochs.find(world); return i==impl_->epochs.end()?0:i->second; }
std::uint64_t FLuaRequire::RefreshWorld(std::uint64_t world) {
    auto i=impl_->owners.find({world,0}); if(i==impl_->owners.end()) return Epoch(world);
    bool changed=false;
    for(auto& module:i->second.session->modules) if(module.second.asset) {
        auto fresh=impl_->cache.Refresh(module.second.asset->projectRelativePath);
        if(fresh->contentHash!=module.second.asset->contentHash) changed=true;
        else module.second.asset=std::move(fresh);
    }
    if(changed) { impl_->retired.emplace_back(world,std::move(i->second)); impl_->owners.erase(i); ++impl_->epochs[world]; }
    return Epoch(world);
}
void FLuaRequire::ClearOwner(std::uint64_t owner) noexcept { auto it=impl_->owners.find({0,owner}); if(it!=impl_->owners.end()) impl_->Erase(it); }
