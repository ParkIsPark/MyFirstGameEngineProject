#include "UScriptSubsystem.h"
#include "LuaInclude.h"
#include "Bindings/LuaCoreBindings.h"

#include <cstdio>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <thread>

namespace
{
    void PropertyInspectionLimit(lua_State* state, lua_Debug*) { lua_sethook(state,PropertyInspectionLimit,LUA_MASKCOUNT,1); luaL_error(state,"property inspection instruction limit exceeded"); }
    struct InspectionAllocator { lua_Alloc original; void* userdata; size_t remaining=16u*1024u*1024u; };
    void* LimitedInspectionAlloc(void* opaque,void* pointer,size_t oldSize,size_t newSize) {
        auto& budget=*static_cast<InspectionAllocator*>(opaque); const size_t originalOldSize=oldSize; if(!pointer) oldSize=0;
        const size_t increase=newSize>oldSize?newSize-oldSize:0;
        if(increase>budget.remaining) return nullptr;
        void* result=budget.original(budget.userdata,pointer,originalOldSize,newSize);
        if(result && increase) budget.remaining-=increase;
        return result;
    }
    int DisableInspectionStringMethods(lua_State* state) {
        lua_pushliteral(state,""); if(!lua_getmetatable(state,-1)) return luaL_error(state,"string metatable unavailable");
        lua_getfield(state,-1,"__index"); const int reference=luaL_ref(state,LUA_REGISTRYINDEX);
        lua_pushnil(state); lua_setfield(state,-2,"__index"); lua_pushinteger(state,reference); return 1;
    }
    int CollectInspectionGarbage(lua_State* state) { lua_gc(state,LUA_GCINSPECT); return 0; }
    int CreateInspectionFinalizerTable(lua_State* state) { lua_newtable(state); const int ref=luaL_ref(state,LUA_REGISTRYINDEX); lua_pushinteger(state,ref); return 1; }
    int DisableInspectionFinalizers(lua_State* state) {
        char error[512]={}; try { DisableInspectionCoreFinalizers(state,1); } catch(const std::exception& e) { std::snprintf(error,sizeof(error),"%s",e.what()); } catch(...) { std::snprintf(error,sizeof(error),"cannot prepare inspection"); }
        if(error[0]) return luaL_error(state,"%s",error); return 0;
    }
    int RestoreInspectionFinalizers(lua_State* state) { RestoreInspectionCoreFinalizers(state,1); return 0; }
    int CreateRegistryThread(lua_State* state)
    {
        lua_State* registry = lua_newthread(state);
        if (!lua_checkstack(registry, 2)) return luaL_error(state, "cannot reserve Lua registry cleanup stack");
        const int reference = luaL_ref(state, LUA_REGISTRYINDEX);
        lua_pushinteger(state, reference);
        lua_pushlightuserdata(state, registry);
        return 2;
    }

    int InstanceGetMetatable(lua_State* state)
    {
        luaL_checkany(state, 1);
        // Primitive metatables belong to the shared VM. In particular the
        // string metatable exposes its shared string library through __index.
        if (!lua_istable(state, 1) && !lua_isuserdata(state, 1))
        {
            lua_pushnil(state);
            return 1;
        }
        if (!lua_getmetatable(state, 1)) { lua_pushnil(state); return 1; }
        lua_pushliteral(state, "__metatable");
        lua_rawget(state, -2);
        if (lua_isnil(state, -1)) lua_pop(state, 1);
        return 1;
    }
    int InstanceRawSet(lua_State* state)
    {
        luaL_checktype(state,1,LUA_TTABLE); luaL_checkany(state,2); luaL_checkany(state,3);
        if(lua_getmetatable(state,1)) {
            lua_pushliteral(state,"__rawset_locked"); lua_rawget(state,-2);
            const bool protectedTable=lua_toboolean(state,-1)!=0; lua_pop(state,2);
            if(protectedTable) return luaL_error(state,"cannot rawset a protected table");
        }
        lua_settop(state,3); lua_rawset(state,1); lua_settop(state,1); return 1;
    }

    int BuildSafeGlobals(lua_State* state)
    {
        lua_newtable(state);
        const int safe = lua_gettop(state);
        lua_pushglobaltable(state);
        lua_pushnil(state);
        while (lua_next(state, -2))
        {
            // Tables are copied directly into each instance; omitting them
            // here prevents nil/removal in an instance revealing a shared table.
            const char* key = lua_type(state, -2) == LUA_TSTRING ? lua_tostring(state, -2) : nullptr;
            const bool solStorage = key && std::strncmp(key, "sol.", 4) == 0;
            if (solStorage && lua_isuserdata(state, -1) && lua_getmetatable(state, -1)) {
                lua_pushboolean(state, 0); lua_setfield(state, -2, "__metatable"); lua_pop(state, 1);
            }
            if (!lua_istable(state, -1) && !lua_isuserdata(state, -1) && !solStorage && (!key || std::strcmp(key, "load") != 0))
            {
                lua_pushvalue(state, -2);
                lua_pushvalue(state, -2);
                lua_rawset(state, safe);
            }
            lua_pop(state, 1);
        }
        lua_pop(state, 1);
        lua_pushcfunction(state, InstanceGetMetatable);
        lua_setfield(state, safe, "getmetatable");
        lua_pushcfunction(state, InstanceRawSet); lua_setfield(state, safe, "rawset");
        // Registry growth may allocate: keep it inside this protected frame.
        const int reference = luaL_ref(state, LUA_REGISTRYINDEX);
        lua_pushinteger(state, reference);
        return 1;
    }

    int OpenLibraries(lua_State* state)
    {
        const luaL_Reg libraries[] = {
            {LUA_GNAME, luaopen_base}, {LUA_COLIBNAME, luaopen_coroutine},
            {LUA_TABLIBNAME, luaopen_table}, {LUA_STRLIBNAME, luaopen_string},
            {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8}
        };
        for (const auto& library : libraries)
        {
            luaL_requiref(state, library.name, library.func, 1);
            lua_pop(state, 1);
        }
        lua_pushnil(state);
        lua_setglobal(state, "dofile");
        lua_pushnil(state);
        lua_setglobal(state, "loadfile");
        InstallLuaCoroutineGuard(state);
        return 0;
    }
}

UScriptSubsystem::UScriptSubsystem(FLuaLogSink logSink) : logSink_(std::move(logSink))
{
    bindings_.SetVmLifecycle([this](lua_State* state) { return state_ == state; },
        [this] { Shutdown(); }, [this] { Init(); });
    if (!logSink_)
        logSink_ = [](std::string_view message) { std::cout << "[Lua] " << message << '\n'; };
    coreState_ = std::make_shared<FLuaCoreState>();
    coreState_->log = logSink_;
    const auto thread=std::this_thread::get_id(); coreState_->isGameThread=[thread] { return std::this_thread::get_id()==thread; };
    bindings_.Register("Engine.Log", [this](lua_State* state) {
        lua_newtable(state);
        lua_pushlightuserdata(state, this);
        lua_pushcclosure(state, Log, 1);
        lua_setfield(state, -2, "Log");
        lua_setglobal(state, "Engine");
    });
    bindings_.Register("Core", [this](lua_State* state) { InstallLuaCoreBindings(state, *this); });
}

UScriptSubsystem::~UScriptSubsystem() { Shutdown(); }

void UScriptSubsystem::SetLogSink(FLuaLogSink sink)
{
    logSink_ = sink ? std::move(sink) : FLuaLogSink([](std::string_view message) { std::cout << "[Lua] " << message << '\n'; });
    coreState_->log = logSink_;
}

void UScriptSubsystem::Init()
{
    if (state_) return;
    try
    {
        state_ = luaL_newstate();
        if (!state_) throw std::runtime_error("cannot allocate Lua state");
        lua_pushcfunction(state_, OpenLibraries);
        if (lua_pcall(state_, 0, 0, 0) != LUA_OK)
        {
            const char* error = lua_type(state_, -1) == LUA_TSTRING ? lua_tostring(state_, -1) : nullptr;
            throw std::runtime_error(error ? error : "library initialization failed");
        }
        bindings_.InstallAll(state_);
        lua_pushcfunction(state_, CreateRegistryThread);
        if (lua_pcall(state_, 0, 2, 0) != LUA_OK)
        {
            const char* error = lua_type(state_, -1) == LUA_TSTRING ? lua_tostring(state_, -1) : nullptr;
            throw std::runtime_error(error ? error : "registry cleanup initialization failed");
        }
        registryThread_ = static_cast<int>(lua_tointeger(state_, -2));
        registryState_ = static_cast<lua_State*>(lua_touserdata(state_, -1));
        lua_pop(state_, 2);
        events_.Bind(state_, registryState_);
        lua_pushcfunction(state_, BuildSafeGlobals);
        if (lua_pcall(state_, 0, 1, 0) != LUA_OK)
        {
            const char* error = lua_type(state_, -1) == LUA_TSTRING ? lua_tostring(state_, -1) : nullptr;
            throw std::runtime_error(error ? error : "safe-global initialization failed");
        }
        safeGlobals_ = static_cast<int>(lua_tointeger(state_, -1));
        lua_pop(state_, 1);
        cache_ = std::make_unique<FLuaScriptCache>(state_, projectRoot_);
        require_ = std::make_unique<FLuaRequire>(state_, registryState_, *cache_);
    }
    catch (const std::exception& error)
    {
        Shutdown();
        ReportInitFailure(error.what());
    }
    catch (...)
    {
        Shutdown();
        ReportInitFailure("unknown native exception");
    }
}

void UScriptSubsystem::Shutdown()
{
    if (!state_) return;
    // Instances may be held by components through unique_ptr. Invalidate those
    // handles and release their references before closing the borrowed VM.
    while (!instances_.empty()) (*instances_.begin())->Release();
    events_.Reset();
    require_.reset();
    cache_.reset();
    // Only an early Init failure can lack this private stack; in that case no
    // subsystem registry references have been created yet.
    if (registryState_)
    {
        luaL_unref(registryState_, LUA_REGISTRYINDEX, safeGlobals_);
        luaL_unref(registryState_, LUA_REGISTRYINDEX, registryThread_);
    }
    safeGlobals_ = LUA_NOREF;
    registryThread_ = LUA_NOREF;
    registryState_ = nullptr;
    lua_State* closing = state_;
    state_ = nullptr;
    lua_close(closing);
    bindings_.NotifyVmClosed();
}

FLuaBindingRegistry& UScriptSubsystem::Bindings() { return bindings_; }
lua_State* UScriptSubsystem::State() const noexcept { return state_; }

void UScriptSubsystem::SetProjectRoot(std::filesystem::path projectRoot)
{
    if (!instances_.empty()) throw std::logic_error("cannot change Lua project root while instances are live");
    auto root = std::filesystem::canonical(projectRoot);
    if (!std::filesystem::is_directory(root)) throw std::invalid_argument("Lua project root must be a directory");
    auto cache = state_ ? std::make_unique<FLuaScriptCache>(state_, root) : nullptr;
    projectRoot_ = std::move(root);
    require_.reset();
    cache_ = std::move(cache);
    if (cache_) require_ = std::make_unique<FLuaRequire>(state_, registryState_, *cache_);
}

std::shared_ptr<const FLuaScriptAsset> UScriptSubsystem::LoadScriptAsset(const std::filesystem::path& path)
{
    try
    {
        if (!cache_) throw std::runtime_error("script subsystem is not initialized");
        return cache_->Load(path);
    }
    catch (const std::exception& error)
    {
        try { logSink_("Lua load [" + path.generic_u8string() + "] [asset]: " + error.what()); }
        catch (...) {}
    }
    catch (...) {}
    return {};
}

std::unique_ptr<FLuaScriptInstance> UScriptSubsystem::CreateScriptInstance(
    const std::filesystem::path& path, std::string diagnosticOwner, std::function<void(lua_State*)> actorPusher, std::uint64_t worldId, const FLuaProperties& properties)
{
    return CreateInstance(path, std::move(diagnosticOwner), false, std::move(actorPusher), worldId, properties);
}

std::unique_ptr<FLuaScriptInstance> UScriptSubsystem::CreateWorldScriptInstance(const std::filesystem::path& path, std::uint64_t worldId)
{
    return CreateInstance(path, "ScriptSubsystem", true, {}, worldId);
}

std::unique_ptr<FLuaScriptInstance> UScriptSubsystem::CreateInstance(
    const std::filesystem::path& path, std::string diagnosticOwner, bool worldSubsystem, std::function<void(lua_State*)> actorPusher, std::uint64_t worldId, const FLuaProperties& properties, bool inspection)
{
    try
    {
        if (!cache_) throw std::runtime_error("script subsystem is not initialized");
        auto instance = std::unique_ptr<FLuaScriptInstance>(new FLuaScriptInstance(
            this, state_, cache_->Load(path), diagnosticOwner, logSink_, worldSubsystem, std::move(actorPusher), properties));
        instances_.insert(instance.get());
        instance->worldId_ = worldId; instance->inspection_ = inspection;
        instance->eventOwner_ = events_.AddOwner(worldId, "Lua " + diagnosticOwner + " Path=\"" +
            instance->asset_->projectRelativePath.generic_u8string() + "\"", logSink_, instance->schedulerId_);
        if (!instance->Initialize(safeGlobals_)) return {};
        return instance;
    }
    catch (const std::exception& error)
    {
        try { logSink_("Lua " + diagnosticOwner + " Path=\"" + path.generic_u8string() +
            "\" Phase=load: " + error.what()); }
        catch (...) {}
    }
    catch (...)
    {
        try { logSink_("Lua " + diagnosticOwner + " Path=\"" + path.generic_u8string() +
            "\" Phase=load: unknown native exception"); }
        catch (...) {}
    }
    return {};
}

std::shared_ptr<const FLuaScriptAsset> UScriptSubsystem::RefreshScriptAsset(const std::filesystem::path& path)
{
    try { return cache_ ? cache_->Refresh(path) : nullptr; }
    catch (const std::exception& e) { try { logSink_(std::string("Lua hot reload: ")+e.what()); } catch (...) {} return {}; }
}

std::uint64_t UScriptSubsystem::RequireEpoch(std::uint64_t world) const noexcept { return require_ ? require_->Epoch(world) : 0; }
bool UScriptSubsystem::ProbeScriptRevision(const std::filesystem::path& path, FLuaSourceRevision& revision) const noexcept { return cache_ && cache_->Probe(path,revision); }
std::uint64_t UScriptSubsystem::ProbeInspectionModules() noexcept { try { return require_ ? require_->ProbeInspectionWorld() : 0; } catch (...) { return RequireEpoch(0); } }
std::uint64_t UScriptSubsystem::RefreshRequireWorld(std::uint64_t world) noexcept {
    try { return require_ ? require_->RefreshWorld(world) : 0; }
    catch (const std::exception& e) { try { logSink_(std::string("Lua module reload: ")+e.what()); } catch (...) {} return RequireEpoch(world); }
}

void UScriptSubsystem::ClearRequireWorld(std::uint64_t world) noexcept { if (require_) require_->ClearWorld(world); }

std::shared_ptr<const FLuaScriptAsset> UScriptSubsystem::CachedScriptAsset(const std::filesystem::path& path) const { return cache_ ? cache_->FindCached(path) : nullptr; }

void UScriptSubsystem::ClearScriptCache()
{
    if (!instances_.empty()) throw std::logic_error("cannot clear Lua cache while instances are live");
    if (cache_) cache_->Clear();
}

bool UScriptSubsystem::InspectProperties(const std::filesystem::path& path, FLuaProperties& defaults)
{
    if (!state_ || !instances_.empty()) return false;
    const int gcRunning=lua_gc(state_,LUA_GCISRUNNING); lua_gc(state_,LUA_GCSTOP);
    const int top=lua_gettop(state_); if(!lua_checkstack(state_,8)) { if(gcRunning) lua_gc(state_,LUA_GCRESTART); return false; }
    lua_pushcfunction(state_,CreateInspectionFinalizerTable);
    if(lua_pcall(state_,0,1,0)!=LUA_OK) { lua_settop(state_,top); if(gcRunning) lua_gc(state_,LUA_GCRESTART); return false; }
    const int finalizerTable=static_cast<int>(lua_tointeger(state_,-1)); lua_settop(state_,top);
    lua_pushcfunction(state_,DisableInspectionFinalizers); lua_rawgeti(state_,LUA_REGISTRYINDEX,finalizerTable);
    if(lua_pcall(state_,1,0,0)!=LUA_OK) {
        lua_settop(state_,top); lua_pushcfunction(state_,RestoreInspectionFinalizers); lua_rawgeti(state_,LUA_REGISTRYINDEX,finalizerTable); lua_pcall(state_,1,0,0);
        lua_settop(state_,top); luaL_unref(state_,LUA_REGISTRYINDEX,finalizerTable); if(gcRunning) lua_gc(state_,LUA_GCRESTART); return false;
    }
    lua_pushcfunction(state_,DisableInspectionStringMethods);
    if(lua_pcall(state_,0,1,0)!=LUA_OK) {
        lua_settop(state_,top); lua_pushcfunction(state_,RestoreInspectionFinalizers); lua_rawgeti(state_,LUA_REGISTRYINDEX,finalizerTable); lua_pcall(state_,1,0,0);
        lua_settop(state_,top); luaL_unref(state_,LUA_REGISTRYINDEX,finalizerTable); if(gcRunning) lua_gc(state_,LUA_GCRESTART); return false;
    }
    const int stringIndex=static_cast<int>(lua_tointeger(state_,-1)); lua_settop(state_,top);
    const auto hook=lua_gethook(state_); const int mask=lua_gethookmask(state_), count=lua_gethookcount(state_);
    void* allocatorData=nullptr; const auto allocator=lua_getallocf(state_,&allocatorData);
    InspectionAllocator budget{allocator,allocatorData};
    const size_t sourceLimit=cache_?cache_->SetSourceLimit(4u*1024u*1024u):0;
    struct Restore {
        lua_State* state; lua_Hook hook; int mask,count,stringIndex,finalizerTable,top,gcRunning; lua_Alloc allocator; void* allocatorData; FLuaScriptCache* cache; size_t sourceLimit;
        ~Restore() {
            lua_setallocf(state,allocator,allocatorData);
            lua_pushcfunction(state,CollectInspectionGarbage); if(lua_pcall(state,0,0,0)!=LUA_OK) lua_pop(state,1);
            lua_sethook(state,hook,mask,count); if(cache) cache->SetSourceLimit(sourceLimit);
            lua_pushliteral(state,""); if(lua_getmetatable(state,-1)) { lua_rawgeti(state,LUA_REGISTRYINDEX,stringIndex); lua_setfield(state,-2,"__index"); lua_pop(state,1); }
            lua_settop(state,top); luaL_unref(state,LUA_REGISTRYINDEX,stringIndex);
            lua_pushcfunction(state,RestoreInspectionFinalizers); lua_rawgeti(state,LUA_REGISTRYINDEX,finalizerTable); if(lua_pcall(state,1,0,0)!=LUA_OK) lua_pop(state,1);
            luaL_unref(state,LUA_REGISTRYINDEX,finalizerTable); if(gcRunning) lua_gc(state,LUA_GCRESTART);
        }
    } restore{state_,hook,mask,count,stringIndex,finalizerTable,top,gcRunning,allocator,allocatorData,cache_.get(),sourceLimit};
    lua_setallocf(state_,LimitedInspectionAlloc,&budget); lua_sethook(state_,PropertyInspectionLimit,LUA_MASKCOUNT,100000);
    if (cache_) cache_->Clear(); // All compilation, including require, now occurs under the inspection limits.
    auto instance=CreateInstance(path,"Property inspection",false,[](lua_State* s){lua_pushnil(s);},0,{},true);
    if(!instance) return false;
    defaults=instance->DefaultProperties(); return true;
}

int UScriptSubsystem::Log(lua_State* state)
{
    if (lua_type(state, 1) != LUA_TSTRING)
        return luaL_error(state, "Engine.Log expects a string message");
    auto* scripts = static_cast<UScriptSubsystem*>(lua_touserdata(state, lua_upvalueindex(1)));
    if (scripts->coreState_->isGameThread && !scripts->coreState_->isGameThread()) return luaL_error(state,"script services require the game thread");
    size_t length = 0;
    const char* message = lua_tolstring(state, 1, &length);
    // No allocating Lua call may run inside a C++ catch scope: even pushing
    // an error string can longjmp on allocation failure. Trivial scratch storage
    // keeps both error conversion and lua_error outside exception unwinding.
    char sinkError[1024] = {};
    try
    {
        scripts->logSink_(std::string_view(message, length));
        return 0;
    }
    catch (const std::exception& error)
    {
        std::snprintf(sinkError, sizeof(sinkError), "Engine.Log sink failed: %s", error.what());
    }
    catch (...)
    {
        std::snprintf(sinkError, sizeof(sinkError), "Engine.Log sink failed: unknown native exception");
    }
    lua_pushstring(state, sinkError);
    return lua_error(state);
}

void UScriptSubsystem::ReportInitFailure(std::string_view detail) noexcept
{
    try { logSink_("UScriptSubsystem::Init: " + std::string(detail)); }
    catch (...)
    {
        // Diagnostic sinks must never turn a recoverable startup error into an
        // exception crossing the engine's lifecycle boundary.
        try { std::cerr << "[Lua] UScriptSubsystem::Init: " << detail << '\n'; }
        catch (...) {}
    }
}
