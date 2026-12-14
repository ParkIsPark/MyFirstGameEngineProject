#include "FLuaScriptInstance.h"
#include "UScriptSubsystem.h"
#include "LuaInclude.h"

#include <utility>

namespace
{
    const char* const CallbackNames[] = {"BeginPlay", "Tick", "EndPlay"};
    const char* const WorldCallbackNames[] = {"Initialize", "Tick", "Deinitialize", "OnStart", "OnActorSpawned", "OnActorDestroyed", "OnLevelLoaded"};
    struct FActorCall { int callback, self; const std::function<void(lua_State*)>* pushActor; };
    int Traceback(lua_State* state)
    {
        const char* message = lua_type(state, 1) == LUA_TSTRING ? lua_tostring(state, 1) : "non-string Lua error";
        luaL_traceback(state, state, message, 1);
        return 1;
    }

    // All functions called inside Lua's protected frame use only trivial local
    // values; Lua allocation errors may longjmp, never bypass C++ destructors.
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

FLuaScriptInstance::FLuaScriptInstance(UScriptSubsystem* owner, lua_State* state,
    std::shared_ptr<const FLuaScriptAsset> asset, std::string diagnosticOwner,
    std::function<void(std::string_view)> errorSink, bool worldSubsystem, std::function<void(lua_State*)> actorPusher)
    : owner_(owner), state_(state), asset_(std::move(asset)),
      diagnosticOwner_(std::move(diagnosticOwner)), errorSink_(std::move(errorSink)), worldSubsystem_(worldSubsystem), actorPusher_(std::move(actorPusher)) {}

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
    const int result = lua_pcall(state_, 2, 0, errorHandler);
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
        if (lua_istable(state, -1) && !lua_rawequal(state, -1, globals))
        {
            lua_pushvalue(state, -2);
            CloneTable(state, -2, copies);
            lua_rawset(state, environment);
        }
        lua_pop(state, 1);
    }
    lua_pop(state, 2); // globals, clone map
    lua_newtable(state);
    lua_pushvalue(state, 2);
    lua_setfield(state, -2, "__index");
    lua_pushboolean(state, 0);
    lua_setfield(state, -2, "__metatable");
    lua_setmetatable(state, environment);
    instance->owner_->events_.PushTable(state, instance->eventOwner_);
    lua_setfield(state, environment, "Events");
    if (instance->owner_->worldBinder_ && instance->worldId_) {
        lua_pushvalue(state, environment);
        instance->owner_->worldBinder_(state, instance->worldId_);
        lua_pop(state, 1);
    }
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
    int callbackTable = environment;
    if (instance->worldSubsystem_) {
        if (!lua_istable(state, -1)) return luaL_error(state, "script subsystem must return a table");
        lua_pushvalue(state, -1);
        instance->self_ = luaL_ref(state, LUA_REGISTRYINDEX);
        callbackTable = lua_gettop(state);
    }
    else if (instance->actorPusher_ && lua_istable(state, -1)) {
        callbackTable = lua_gettop(state);
        instance->actorPusher_(state);
        lua_setfield(state, callbackTable, "Actor");
        lua_pushvalue(state, callbackTable);
        instance->self_ = luaL_ref(state, LUA_REGISTRYINDEX);
        instance->actorTable_ = true;
    }
    for (int index = 0; index != (instance->worldSubsystem_ ? 7 : 3); ++index)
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
    if (state_)
    {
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
    if (!state_) return false;
    if (callback == LUA_NOREF) return true;
    const int top = lua_gettop(state_);
    if (!lua_checkstack(state_, 4)) { Report(phase, "cannot grow Lua stack"); return false; }
    lua_pushcfunction(state_, Traceback);
    const int errorHandler = lua_gettop(state_);
    lua_rawgeti(state_, LUA_REGISTRYINDEX, callback);
    if (worldSubsystem_ || actorTable_) lua_rawgeti(state_, LUA_REGISTRYINDEX, self_);
    if (hasDelta) lua_pushnumber(state_, static_cast<lua_Number>(delta));
    const int status = lua_pcall(state_, ((worldSubsystem_ || actorTable_) ? 1 : 0) + (hasDelta ? 1 : 0), 0, errorHandler);
    if (status != LUA_OK)
    {
        const char* detail = lua_type(state_, -1) == LUA_TSTRING ? lua_tostring(state_, -1) : nullptr;
        Report(phase, detail ? detail : "non-string Lua error");
    }
    lua_settop(state_, top);
    return status == LUA_OK;
}

bool FLuaScriptInstance::BeginPlay() noexcept { return Call(callbacks_[0], worldSubsystem_ ? "Initialize" : "BeginPlay", false, 0); }
bool FLuaScriptInstance::Tick(float delta) noexcept { return Call(callbacks_[1], "Tick", true, delta); }
void FLuaScriptInstance::EndPlay() noexcept {
    Call(callbacks_[2], worldSubsystem_ ? "Deinitialize" : "EndPlay", false, 0);
    if (owner_ && eventOwner_) { owner_->events_.RemoveOwner(eventOwner_); eventOwner_ = 0; }
}
bool FLuaScriptInstance::OnStart() noexcept { return Call(callbacks_[3], "OnStart", false, 0); }
bool FLuaScriptInstance::OnLevelLoaded() noexcept { return Call(callbacks_[6], "OnLevelLoaded", false, 0); }
bool FLuaScriptInstance::OnActorSpawned(const std::function<void(lua_State*)>& pushActor) noexcept { return CallActor(callbacks_[4], "OnActorSpawned", pushActor); }
bool FLuaScriptInstance::OnActorDestroyed(const std::function<void(lua_State*)>& pushActor) noexcept { return CallActor(callbacks_[5], "OnActorDestroyed", pushActor); }

int FLuaScriptInstance::CallActorProtected(lua_State* state)
{
    const auto* context = static_cast<const FActorCall*>(lua_touserdata(state, 1));
    lua_rawgeti(state, LUA_REGISTRYINDEX, context->callback);
    lua_rawgeti(state, LUA_REGISTRYINDEX, context->self);
    (*context->pushActor)(state);
    lua_call(state, 2, 0);
    return 0;
}
bool FLuaScriptInstance::CallActor(int callback, const char* phase, const std::function<void(lua_State*)>& pushActor) noexcept
{
    if (!state_) return false;
    if (callback == LUA_NOREF) return true;
    const int top = lua_gettop(state_);
    if (!lua_checkstack(state_, 3)) { Report(phase, "cannot grow Lua stack"); return false; }
    const FActorCall context{callback, self_, &pushActor};
    lua_pushcfunction(state_, Traceback); const int handler = lua_gettop(state_);
    lua_pushcfunction(state_, CallActorProtected); lua_pushlightuserdata(state_, const_cast<FActorCall*>(&context));
    const int result = lua_pcall(state_, 1, 0, handler);
    if (result != LUA_OK) {
        const char* detail = lua_type(state_, -1) == LUA_TSTRING ? lua_tostring(state_, -1) : nullptr;
        Report(phase, detail ? detail : "non-string Lua error");
    }
    lua_settop(state_, top); return result == LUA_OK;
}

bool FLuaScriptInstance::HasFunction(std::string_view name) const
{
    for (int index = 0; index != (worldSubsystem_ ? 7 : 3); ++index)
        if (name == (worldSubsystem_ ? WorldCallbackNames[index] : CallbackNames[index])) return state_ && callbacks_[index] != LUA_NOREF;
    return false;
}

void FLuaScriptInstance::Report(const char* phase, const char* detail) noexcept
{
    try
    {
        errorSink_("Lua " + diagnosticOwner_ + " Path=\"" +
            asset_->projectRelativePath.generic_string() + "\" Phase=" + phase + ": " + detail);
    }
    catch (...) {} // Diagnostic sinks cannot escape a lifecycle boundary.
}
