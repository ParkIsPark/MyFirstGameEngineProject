#include "FLuaScriptInstance.h"
#include "UScriptSubsystem.h"
#include "LuaInclude.h"

#include <utility>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace
{
    const char* const CallbackNames[] = {"BeginPlay", "Tick", "EndPlay", "OnHit"};
    const char* const WorldCallbackNames[] = {"Initialize", "Tick", "Deinitialize", "OnStart", "OnActorSpawned", "OnActorDestroyed", "OnLevelLoaded"};
    struct FCoroutineCall { int callback, self, reference = LUA_NOREF, args = 0; bool hasSelf, hasDelta; float delta; const std::function<void(lua_State*)>* pushActor; };
    std::atomic<std::uint64_t> nextScheduler{1};
    std::unordered_map<std::uint64_t, FLuaScriptInstance*>& Schedulers() { static std::unordered_map<std::uint64_t, FLuaScriptInstance*> map; return map; }
    struct FRunning { FLuaScriptInstance* owner; bool canWait; };
    thread_local std::vector<lua_State*> runningStack;
    thread_local std::vector<std::uint64_t> executionOwners;
    std::unordered_map<lua_State*,std::uint64_t>& ManagedThreads() { static std::unordered_map<lua_State*,std::uint64_t> value; return value; }
    int GuardCoroutineOperation(lua_State* state) {
        auto* thread=lua_tothread(state,1);
        if(thread && ManagedThreads().count(thread)) { lua_pushboolean(state,0); lua_pushliteral(state,"engine-managed coroutine cannot be resumed or closed manually"); return 2; }
        const int n=lua_gettop(state); lua_pushvalue(state,lua_upvalueindex(1)); lua_insert(state,1); lua_call(state,n,LUA_MULTRET); return lua_gettop(state);
    }
    void ReleaseThread(lua_State* registry,int reference) noexcept {
        lua_rawgeti(registry,LUA_REGISTRYINDEX,reference); auto* thread=lua_tothread(registry,-1); lua_pop(registry,1);
        if(thread) {
            auto found=ManagedThreads().find(thread);
            try { FLuaExecutionScope scope(found==ManagedThreads().end()?0:found->second); lua_closethread(thread,registry); }
            catch (...) { lua_closethread(thread,registry); }
            ManagedThreads().erase(thread);
        }
        luaL_unref(registry,LUA_REGISTRYINDEX,reference);
    }
    std::unordered_map<lua_State*, FRunning>& RunningCoroutines() { static std::unordered_map<lua_State*, FRunning> map; return map; }
    int Traceback(lua_State* state)
    {
        const char* message = lua_type(state, 1) == LUA_TSTRING ? lua_tostring(state, 1) : "non-string Lua error";
        luaL_traceback(state, state, message, 1);
        return 1;
    }
    int CoroutineTraceback(lua_State* state) {
        auto* thread = static_cast<lua_State*>(lua_touserdata(state, 1));
        const char* message = lua_type(thread, -1) == LUA_TSTRING ? lua_tostring(thread, -1) : "non-string Lua error";
        luaL_traceback(state, thread, message, 1); return 1;
    }

    // All functions called inside Lua's protected frame use only trivial local
    // values; Lua allocation errors may longjmp, never bypass C++ destructors.
    bool InspectionTable(const char* key) {
        if(!key) return false;
        for(const char* allowed : {"math","string","table","utf8","Vec3","Quat","Color"}) if(std::strcmp(key,allowed)==0) return true;
        return false;
    }
    void CloneTable(lua_State* state, int source, int copies)
    {
        if (!lua_checkstack(state, 8)) luaL_error(state, "library table nesting exceeds Lua stack");
        source = lua_absindex(state, source);
        copies = lua_absindex(state, copies);
        lua_pushvalue(state, source);
        lua_rawget(state, copies);
        if (!lua_isnil(state, -1)) return;
        lua_pop(state, 1);
        lua_newtable(state);
        const int clone = lua_gettop(state);
        lua_pushvalue(state, source);
        lua_pushvalue(state, clone);
        lua_rawset(state, copies);
        lua_pushnil(state);
        while (lua_next(state, source))
        {
            if (lua_istable(state, -2)) CloneTable(state, -2, copies);
            else lua_pushvalue(state, -2);
            if (lua_istable(state, -2)) CloneTable(state, -2, copies);
            else lua_pushvalue(state, -2);
            lua_rawset(state, clone);
            lua_pop(state, 1);
        }
    }
}

std::uint64_t CurrentLuaExecutionOwner() noexcept { return executionOwners.empty()?0:executionOwners.back(); }
FLuaExecutionScope::FLuaExecutionScope(std::uint64_t owner) { executionOwners.push_back(owner); }
FLuaExecutionScope::~FLuaExecutionScope() { executionOwners.pop_back(); }

void InstallLuaCoroutineGuard(lua_State* state) {
    lua_getglobal(state,"coroutine");
    for(const char* name : {"resume","close"}) { lua_getfield(state,-1,name); lua_pushcclosure(state,GuardCoroutineOperation,1); lua_setfield(state,-2,name); }
    lua_pop(state,1);
}

FLuaScriptInstance::FLuaScriptInstance(UScriptSubsystem* owner, lua_State* state,
    std::shared_ptr<const FLuaScriptAsset> asset, std::string diagnosticOwner,
    std::function<void(std::string_view)> errorSink, bool worldSubsystem, std::function<void(lua_State*)> actorPusher, FLuaProperties overrides)
    : owner_(owner), state_(state), asset_(std::move(asset)),
      diagnosticOwner_(std::move(diagnosticOwner)), errorSink_(std::move(errorSink)), propertyOverrides_(std::move(overrides)), worldSubsystem_(worldSubsystem), actorPusher_(std::move(actorPusher)) {
    diagnosticContext_ = "Lua " + diagnosticOwner_ + " Path=\"" + asset_->projectRelativePath.generic_u8string() + "\"";
    schedulerId_ = nextScheduler.fetch_add(1, std::memory_order_relaxed);
    Schedulers().emplace(schedulerId_, this);
}

FLuaScriptInstance::~FLuaScriptInstance() { Release(); }

bool FLuaScriptInstance::Initialize(int safeGlobals)
{
    const int top = lua_gettop(state_);
    if (!lua_checkstack(state_, 4))
    {
        Report("top-level", "cannot grow Lua stack for instance initialization");
        return false;
    }
    lua_pushcfunction(state_, Traceback);
    const int errorHandler = lua_gettop(state_);
    lua_pushcfunction(state_, InitializeProtected);
    lua_pushlightuserdata(state_, this);
    lua_rawgeti(state_, LUA_REGISTRYINDEX, safeGlobals);
    int result=LUA_ERRRUN;
    try { FLuaExecutionScope scope(schedulerId_); result=lua_pcall(state_, 2, 0, errorHandler); }
    catch (...) { lua_settop(state_,top); Report("top-level","cannot set script execution context"); return false; }
    if (result != LUA_OK)
    {
        const char* detail = lua_type(state_, -1) == LUA_TSTRING ? lua_tostring(state_, -1) : nullptr;
        Report("top-level", detail ? detail : "non-string Lua error");
    }
    lua_settop(state_, top);
    return result == LUA_OK;
}

int FLuaScriptInstance::InitializeProtected(lua_State* state)
{
    auto* instance = static_cast<FLuaScriptInstance*>(lua_touserdata(state, 1));
    // Keep the subsystem's safe scalar/function globals on the stack at index 2.
    if (luaL_loadbufferx(state,
        reinterpret_cast<const char*>(instance->asset_->compiledChunk.data()),
        instance->asset_->compiledChunk.size(), "cached script", "b") != LUA_OK)
        return lua_error(state);
    const int chunk = lua_gettop(state);
    lua_newtable(state);
    const int environment = lua_gettop(state);
    lua_pushvalue(state, environment);
    lua_setfield(state, environment, "_G");
    lua_newtable(state);
    const int copies = lua_gettop(state);
    lua_pushglobaltable(state);
    const int globals = lua_gettop(state);
    // Register _G's copy before recursively cloning module tables with cycles.
    lua_pushvalue(state, globals);
    lua_pushvalue(state, environment);
    lua_rawset(state, copies);
    lua_pushnil(state);
    while (lua_next(state, globals))
    {
        const char* key = lua_type(state, -2) == LUA_TSTRING ? lua_tostring(state, -2) : nullptr;
        if (lua_istable(state, -1) && (!instance->inspection_ || InspectionTable(key)) && (!key || std::strncmp(key, "sol.", 4) != 0) && !lua_rawequal(state, -1, globals))
        {
            lua_pushvalue(state, -2);
            CloneTable(state, -2, copies);
            if(instance->inspection_ && key && !std::strcmp(key,"string")) {
                for(const char* unsafe : {"match","find","gsub","gmatch"}) { lua_pushnil(state); lua_setfield(state,-2,unsafe); }
            }
            if(key && (!std::strcmp(key,"Vec3") || !std::strcmp(key,"Color")) && lua_getmetatable(state,-3)) lua_setmetatable(state,-2);
            lua_rawset(state, environment);
        }
        lua_pop(state, 1);
    }
    lua_pop(state, 2); // globals, clone map
    // Time is the one known read-only service userdata; arbitrary globals and
    // sol2's internal storage are never inherited by a script environment.
    lua_getglobal(state, "Time"); lua_setfield(state, environment, "Time");
    lua_newtable(state);
    if(instance->inspection_) {
        lua_newtable(state);
        for(const char* key : {"assert","error","ipairs","next","pairs","select","tonumber","tostring","type","rawequal","rawget","rawlen","rawset","getmetatable","_VERSION","Vec3","Quat","Color"}) {
            lua_getfield(state,2,key); lua_setfield(state,-2,key);
        }
    } else lua_pushvalue(state, 2);
    lua_setfield(state, -2, "__index");
    lua_pushboolean(state, 0);
    lua_setfield(state, -2, "__metatable");
    lua_setmetatable(state, environment);
    if (!instance->inspection_) {
    char eventError[1024]={};
    try { instance->owner_->events_.PushTable(state, instance->eventOwner_); }
    catch (const std::exception& e) { std::snprintf(eventError,sizeof(eventError),"%s",e.what()); }
    catch (...) { std::snprintf(eventError,sizeof(eventError),"unknown event binding error"); }
    if(eventError[0]) return luaL_error(state,"%s",eventError);
    lua_setfield(state, environment, "Events");
    lua_pushcfunction(state, Wait); lua_setfield(state, environment, "Wait");
    lua_newtable(state);
    lua_pushinteger(state, static_cast<lua_Integer>(instance->schedulerId_));
    lua_pushcclosure(state, TimerAfter, 1); lua_setfield(state, -2, "After");
    lua_setfield(state, environment, "Timer");
    }
    if (instance->owner_->worldTokenResolver_ && instance->worldId_) {
        char error[1024]={};
        try { const auto token=instance->owner_->worldTokenResolver_(instance->worldId_); instance->owner_->bindings_.InstallWorld(state,environment,token); }
        catch (const std::exception& e) { std::snprintf(error,sizeof(error),"%s",e.what()); }
        catch (...) { std::snprintf(error,sizeof(error),"unknown world binding error"); }
        if(error[0]) return luaL_error(state,"%s",error);
    }
    if (instance->owner_->instanceBinder_ && instance->worldId_) {
        lua_pushvalue(state, environment);
        char error[1024]={};
        try { instance->owner_->instanceBinder_(state, instance->owner_->registryState_, instance->worldId_, instance->schedulerId_,
            instance->owner_->projectRoot_, instance->diagnosticContext_, instance->errorSink_); }
        catch (const std::exception& e) { std::snprintf(error,sizeof(error),"%s",e.what()); }
        catch (...) { std::snprintf(error,sizeof(error),"unknown UI initialization error"); }
        if (error[0]) return luaL_error(state,"%s",error);
        lua_pop(state, 1);
    }
    char requireError[1024]={};
    try { instance->owner_->require_->Install(state, environment, instance->worldId_, instance->schedulerId_); }
    catch (const std::exception& e) { std::snprintf(requireError,sizeof(requireError),"%s",e.what()); }
    catch (...) { std::snprintf(requireError,sizeof(requireError),"require initialization failed"); }
    if (requireError[0]) return luaL_error(state,"%s",requireError);
    lua_pushvalue(state, environment);
    instance->environment_ = luaL_ref(state, LUA_REGISTRYINDEX);
    lua_pushvalue(state, environment);
    if (!lua_setupvalue(state, chunk, 1))
        return luaL_error(state, "cached chunk has no _ENV upvalue");
    if (instance->actorPusher_) {
        lua_newtable(state);
        instance->actorPusher_(state);
        lua_setfield(state, -2, "Actor");
        lua_setfield(state, environment, "self");
    }
    lua_pushvalue(state, chunk);
    lua_call(state, 0, 1); // protected by Initialize's pcall
    if (lua_istable(state,-1)) {
        char propertyError[1024]={};
        try { ReadLuaProperties(state,-1,instance->defaultProperties_); }
        catch(const std::exception& e) { std::snprintf(propertyError,sizeof(propertyError),"%s",e.what()); }
        catch(...) { std::snprintf(propertyError,sizeof(propertyError),"invalid Properties"); }
        if(propertyError[0]) return luaL_error(state,"%s",propertyError);
        ApplyLuaProperties(state,-1,instance->defaultProperties_,instance->propertyOverrides_);
    }
    int callbackTable = environment;
    if (instance->worldSubsystem_) {
        if (!lua_istable(state, -1)) return luaL_error(state, "script subsystem must return a table");
        lua_pushvalue(state, -1);
        instance->self_ = luaL_ref(state, LUA_REGISTRYINDEX);
        callbackTable = lua_gettop(state);
    }
    else if (instance->actorPusher_ && lua_istable(state, -1)) {
        const int returned = lua_gettop(state);
        bool hasCallback = false;
        for (const char* name : CallbackNames) {
            lua_pushstring(state, name); lua_rawget(state, returned);
            hasCallback = hasCallback || !lua_isnil(state, -1); lua_pop(state, 1);
        }
        if (hasCallback) {
            callbackTable = returned;
            instance->actorPusher_(state);
            lua_setfield(state, callbackTable, "Actor");
            lua_pushvalue(state, callbackTable);
            instance->self_ = luaL_ref(state, LUA_REGISTRYINDEX);
            instance->actorTable_ = true;
        }
        else if (!instance->defaultProperties_.empty()) {
            lua_getfield(state,environment,"self"); ApplyLuaProperties(state,-1,instance->defaultProperties_,instance->propertyOverrides_); lua_pop(state,1);
        }
    }
    for (int index = 0; index != (instance->worldSubsystem_ ? 7 : 4); ++index)
    {
        const char* name = instance->worldSubsystem_ ? WorldCallbackNames[index] : CallbackNames[index];
        lua_pushstring(state, name);
        lua_rawget(state, callbackTable);
        if (lua_isnil(state, -1)) { lua_pop(state, 1); continue; }
        if (!lua_isfunction(state, -1))
            return luaL_error(state, "%s callback must be a function", name);
        instance->callbacks_[index] = luaL_ref(state, LUA_REGISTRYINDEX);
    }
    return 0;
}

void FLuaScriptInstance::Release() noexcept
{
    if (owner_ && owner_->instanceCleanup_ && schedulerId_) { try { owner_->instanceCleanup_(schedulerId_); } catch (...) {} }
    if (owner_ && owner_->require_) owner_->require_->ClearOwner(schedulerId_);
    Schedulers().erase(schedulerId_); schedulerId_ = 0;
    if (state_)
    {
        CancelCoroutines();
        for (int reference : idleThreads_) ReleaseThread(owner_->registryState_, reference);
        idleThreads_.clear();
        if (eventOwner_) owner_->events_.RemoveOwner(eventOwner_);
        eventOwner_ = 0;
        // A private subsystem thread shares this VM's registry and always has
        // scratch space. Cleanup must not depend on growing an occupied caller
        // stack, because destructors must also work under allocation failure.
        lua_State* registry = owner_->registryState_;
        for (int& callback : callbacks_)
        {
            luaL_unref(registry, LUA_REGISTRYINDEX, callback);
            callback = LUA_NOREF;
        }
        luaL_unref(registry, LUA_REGISTRYINDEX, environment_);
        luaL_unref(registry, LUA_REGISTRYINDEX, self_);
        environment_ = LUA_NOREF;
        self_ = LUA_NOREF;
        state_ = nullptr;
    }
    if (owner_)
    {
        owner_->instances_.erase(this);
        owner_ = nullptr;
    }
}

bool FLuaScriptInstance::Call(int callback, const char* phase, bool hasDelta, float delta) noexcept
{
    return StartCoroutine(callback, phase, hasDelta, delta, nullptr);
}

bool FLuaScriptInstance::BeginPlay() noexcept { return Call(callbacks_[0], worldSubsystem_ ? "Initialize" : "BeginPlay", false, 0); }
bool FLuaScriptInstance::Tick(float delta) noexcept {
    if(!TickCoroutines(delta)) return false;
    if(!Call(callbacks_[1], "Tick", true, delta)) { CancelTickCoroutines(); return false; }
    return true;
}
void FLuaScriptInstance::EndPlay() noexcept {
    CancelCoroutines();
    Call(callbacks_[2], worldSubsystem_ ? "Deinitialize" : "EndPlay", false, 0);
    CancelCoroutines();
    if (owner_ && owner_->instanceCleanup_ && schedulerId_) { try { owner_->instanceCleanup_(schedulerId_); } catch (...) {} }
    if (owner_ && eventOwner_) { owner_->events_.RemoveOwner(eventOwner_); eventOwner_ = 0; }
}
bool FLuaScriptInstance::OnStart() noexcept { return Call(callbacks_[3], "OnStart", false, 0); }
bool FLuaScriptInstance::OnLevelLoaded() noexcept { return Call(callbacks_[6], "OnLevelLoaded", false, 0); }
bool FLuaScriptInstance::OnActorSpawned(const std::function<void(lua_State*)>& pushActor) noexcept { return CallActor(callbacks_[4], "OnActorSpawned", pushActor); }
bool FLuaScriptInstance::OnActorDestroyed(const std::function<void(lua_State*)>& pushActor) noexcept { return CallActor(callbacks_[5], "OnActorDestroyed", pushActor); }
bool FLuaScriptInstance::OnHit(const std::function<void(lua_State*)>& pushActor) noexcept { return CallActor(callbacks_[3], "OnHit", pushActor); }

bool FLuaScriptInstance::CallActor(int callback, const char* phase, const std::function<void(lua_State*)>& pushActor) noexcept
{
    return StartCoroutine(callback, phase, false, 0, &pushActor);
}

int FLuaScriptInstance::PrepareCoroutine(lua_State* state)
{
    auto* call = static_cast<FCoroutineCall*>(lua_touserdata(state, 1));
    lua_State* thread;
    if (call->reference == LUA_NOREF) { thread = lua_newthread(state); call->reference = luaL_ref(state, LUA_REGISTRYINDEX); }
    else { lua_rawgeti(state, LUA_REGISTRYINDEX, call->reference); thread=lua_tothread(state,-1); lua_pop(state,1); if(!thread) return luaL_error(state,"coroutine unavailable"); }
    if (!lua_checkstack(thread, 4) || !lua_checkstack(state, 5)) return luaL_error(state, "cannot grow coroutine stack");
    lua_rawgeti(state, LUA_REGISTRYINDEX, call->callback);
    if (call->hasSelf) { lua_rawgeti(state, LUA_REGISTRYINDEX, call->self); ++call->args; }
    if (call->hasDelta) { lua_pushnumber(state, call->delta); ++call->args; }
    if (call->pushActor) { (*call->pushActor)(state); ++call->args; }
    lua_xmove(state, thread, 1 + call->args); return 0;
}
bool FLuaScriptInstance::StartCoroutine(int callback, const char* phase, bool hasDelta, float delta, const std::function<void(lua_State*)>* pushActor) noexcept
{
    if (!state_) return false;
    if (callback == LUA_NOREF) return true;
    const int top = lua_gettop(state_);
    if (!lua_checkstack(state_, 3)) { Report(phase, "cannot grow Lua stack"); return false; }
    FCoroutineCall call{callback, self_, LUA_NOREF, 0, worldSubsystem_ || actorTable_, hasDelta, delta, pushActor};
    if (!idleThreads_.empty()) { call.reference=idleThreads_.back(); idleThreads_.pop_back(); }
    lua_pushcfunction(state_, PrepareCoroutine); lua_pushlightuserdata(state_, &call);
    const int status = lua_pcall(state_, 1, 0, 0);
    if (status != LUA_OK) {
        const char* detail = lua_type(state_, -1) == LUA_TSTRING ? lua_tostring(state_, -1) : "cannot create coroutine";
        Report(phase, detail); lua_settop(state_, top);
        if (call.reference != LUA_NOREF) ReleaseThread(owner_->registryState_, call.reference);
        return false;
    }
    lua_settop(state_, top);
    lua_rawgeti(owner_->registryState_,LUA_REGISTRYINDEX,call.reference); auto* managed=lua_tothread(owner_->registryState_,-1); lua_pop(owner_->registryState_,1);
    try { ManagedThreads()[managed]=schedulerId_; } catch (...) { ReleaseThread(owner_->registryState_,call.reference); Report(phase,"cannot register coroutine"); return false; }
    return ResumeCoroutine(call.reference, call.args, phase);
}
bool FLuaScriptInstance::ResumeCoroutine(int reference, int args, const char* phase) noexcept
{
    if (!state_ || !owner_) return false;
    lua_State* registry = owner_->registryState_;
    lua_rawgeti(registry, LUA_REGISTRYINDEX, reference);
    lua_State* thread = lua_tothread(registry, -1); lua_pop(registry, 1);
    if (!thread) { luaL_unref(registry, LUA_REGISTRYINDEX, reference); Report(phase, "coroutine is unavailable"); return false; }
    const bool canWait=std::strcmp(phase,"EndPlay")!=0 && std::strcmp(phase,"Deinitialize")!=0;
    try { RunningCoroutines().emplace(thread, FRunning{this,canWait}); }
    catch (...) { ReleaseThread(registry,reference); Report(phase, "cannot schedule coroutine"); return false; }
    lua_State* from=state_;
    if(!runningStack.empty()) { const auto it=RunningCoroutines().find(runningStack.back()); if(it!=RunningCoroutines().end() && it->second.owner->state_==state_) from=runningStack.back(); }
    try { runningStack.push_back(thread); } catch (...) { RunningCoroutines().erase(thread); ReleaseThread(registry,reference); Report(phase,"cannot schedule coroutine"); return false; }
    int results=0, status=LUA_ERRRUN;
    try { FLuaExecutionScope scope(schedulerId_); status=lua_resume(thread,from,args,&results); }
    catch (...) { runningStack.pop_back(); RunningCoroutines().erase(thread); ReleaseThread(registry,reference); Report(phase,"cannot set script execution context"); return false; }
    runningStack.pop_back(); RunningCoroutines().erase(thread);
    if (status == LUA_YIELD) {
        const bool valid = results == 1 && lua_type(thread, -1) == LUA_TNUMBER;
        const double seconds = valid ? lua_tonumber(thread, -1) : -1;
        if (valid && std::isfinite(seconds) && seconds >= 0) {
            lua_pop(thread, results);
            try { coroutines_.push_back({reference, static_cast<float>(seconds), phase}); return true; }
            catch (...) { Report(phase, "cannot schedule coroutine"); }
        } else Report(phase, "callback yielded without Wait(seconds)");
    } else if (status != LUA_OK) {
        const int top = lua_gettop(state_);
        if (lua_checkstack(state_, 3)) {
            lua_pushcfunction(state_, CoroutineTraceback); lua_pushlightuserdata(state_, thread);
            if (lua_pcall(state_, 1, 1, 0) == LUA_OK) Report(phase, lua_tostring(state_, -1));
            else Report(phase, "coroutine error (traceback unavailable)");
            lua_settop(state_, top);
        } else Report(phase, "coroutine error (traceback unavailable)");
    }
    if (status == LUA_OK && idleThreads_.empty() && lua_resetthread(thread)==LUA_OK) {
        try { idleThreads_.push_back(reference); return true; } catch (...) {}
    }
    ReleaseThread(registry,reference);
    return status == LUA_OK;
}
bool FLuaScriptInstance::TickCoroutines(float delta) noexcept
{
    if (!state_ || delta < 0) return true;
    bool tickSucceeded=true;
    std::vector<FCoroutine> due; due.swap(coroutines_);
    for (auto& task : due) {
        if (!tickSucceeded && task.phase=="Tick") { ReleaseThread(owner_->registryState_,task.reference); continue; }
        task.remaining -= delta;
        if (task.remaining <= 0) { if(!ResumeCoroutine(task.reference, 0, task.phase.c_str()) && task.phase=="Tick") tickSucceeded=false; }
        else {
            try { coroutines_.push_back(std::move(task)); }
            catch (...) { ReleaseThread(owner_->registryState_,task.reference); Report("Timer", "cannot schedule coroutine"); }
        }
    }
    if(!tickSucceeded) CancelTickCoroutines();
    return tickSucceeded;
}
void FLuaScriptInstance::CancelTickCoroutines() noexcept
{
    std::vector<FCoroutine> pending; pending.swap(coroutines_);
    for(auto& task:pending) if(task.phase!="Tick") {
        try { coroutines_.push_back(std::move(task)); }
        catch (...) { ReleaseThread(owner_->registryState_,task.reference); Report("Timer","cannot schedule coroutine"); }
    }
    // Closing may invoke Lua __close, which may enqueue new timers. Never hold
    // an iterator into coroutines_ while running user code.
    for(auto& task:pending) if(task.phase=="Tick") ReleaseThread(owner_->registryState_,task.reference);
}
void FLuaScriptInstance::CancelCoroutines() noexcept
{
    if(cancelling_) return;
    cancelling_=true; std::vector<FCoroutine> pending; pending.swap(coroutines_);
    if (owner_ && owner_->registryState_) for (auto& task : pending) ReleaseThread(owner_->registryState_, task.reference);
    cancelling_=false;
}
int FLuaScriptInstance::Wait(lua_State* state)
{
    const auto found = RunningCoroutines().find(state);
    if (found == RunningCoroutines().end() || !lua_isyieldable(state)) return luaL_error(state, "Wait requires a coroutine-capable script callback");
    if (!found->second.canWait) return luaL_error(state, "Wait is not available during EndPlay or Deinitialize");
    const lua_Number seconds = luaL_checknumber(state, 1);
    if (!std::isfinite(seconds) || seconds < 0) return luaL_error(state, "Wait expects a non-negative finite duration");
    lua_pushnumber(state, seconds); return lua_yield(state, 1);
}
int FLuaScriptInstance::TimerAfter(lua_State* state)
{
    const auto id = static_cast<std::uint64_t>(lua_tointeger(state, lua_upvalueindex(1)));
    const auto found = Schedulers().find(id);
    if (found == Schedulers().end()) return luaL_error(state, "script has ended");
    if (found->second->cancelling_) return luaL_error(state, "script is ending");
    const lua_Number seconds = luaL_checknumber(state, 1); luaL_checktype(state, 2, LUA_TFUNCTION);
    if (!std::isfinite(seconds) || seconds < 0) return luaL_error(state, "Timer.After expects a non-negative finite duration");
    lua_State* thread = lua_newthread(state);
    const int reference = luaL_ref(state, LUA_REGISTRYINDEX);
    if (!lua_checkstack(thread, 1)) { luaL_unref(state, LUA_REGISTRYINDEX, reference); return luaL_error(state, "cannot grow coroutine stack"); }
    lua_pushvalue(state, 2); lua_xmove(state, thread, 1);
    try { ManagedThreads()[thread]=id; } catch (...) { luaL_unref(state,LUA_REGISTRYINDEX,reference); return luaL_error(state,"cannot register timer"); }
    bool queued = true;
    try { found->second->coroutines_.push_back({reference, static_cast<float>(seconds), "Timer.After"}); }
    catch (...) { queued = false; }
    if (!queued) { ReleaseThread(state, reference); return luaL_error(state, "cannot schedule timer"); }
    return 0;
}

bool FLuaScriptInstance::HasFunction(std::string_view name) const
{
    for (int index = 0; index != (worldSubsystem_ ? 7 : 4); ++index)
        if (name == (worldSubsystem_ ? WorldCallbackNames[index] : CallbackNames[index])) return state_ && callbacks_[index] != LUA_NOREF;
    return false;
}

void FLuaScriptInstance::Report(const char* phase, const char* detail) noexcept
{
    try
    {
        errorSink_("Lua " + diagnosticOwner_ + " Path=\"" +
            asset_->projectRelativePath.generic_u8string() + "\" Phase=" + phase + ": " + detail);
    }
    catch (...) {} // Diagnostic sinks cannot escape a lifecycle boundary.
}
