#include "FLuaEventBus.h"
#include "LuaInclude.h"
#include "FLuaScriptInstance.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
std::atomic<std::uint64_t> nextBus{1};
std::unordered_map<std::uint64_t, FLuaEventBus*>& Buses() { static auto* buses = new std::unordered_map<std::uint64_t, FLuaEventBus*>; return *buses; }
template<int (*Function)(lua_State*)> int Protected(lua_State* state) {
    char error[1024] = {};
    try { return Function(state); }
    catch (const std::exception& e) { std::snprintf(error, sizeof(error), "%s", e.what()); }
    catch (...) { std::snprintf(error, sizeof(error), "unknown native event error"); }
    return luaL_error(state, "%s", error);
}
}
FLuaEventBus::FLuaEventBus() : id_(nextBus.fetch_add(1)), thread_(std::this_thread::get_id()) { Buses().emplace(id_, this); }
FLuaEventBus::~FLuaEventBus() { Reset(); Buses().erase(id_); }
void FLuaEventBus::CheckThread() const {
    if (threadCheck_ ? !threadCheck_() : thread_ != std::this_thread::get_id()) throw std::runtime_error("events require the game thread");
}
void FLuaEventBus::Bind(lua_State* state, lua_State* registry) {
    CheckThread(); if (state_ || !state || !registry) throw std::logic_error("invalid event VM binding");
    state_ = state; registry_ = registry;
}
void FLuaEventBus::RemoveHandler(std::uint64_t token) noexcept {
    const auto found = handlers_.find(token); if (found == handlers_.end()) return;
    if (registry_) luaL_unref(registry_, LUA_REGISTRYINDEX, found->second.reference);
    handlers_.erase(found);
}
void FLuaEventBus::RemoveOwner(std::uint64_t owner) noexcept {
    for (auto it = handlers_.begin(); it != handlers_.end();) {
        if (it->second.owner != owner) { ++it; continue; }
        if (registry_) luaL_unref(registry_, LUA_REGISTRYINDEX, it->second.reference);
        it = handlers_.erase(it);
    }
    owners_.erase(owner);
}
void FLuaEventBus::Reset() noexcept {
    while (!handlers_.empty()) RemoveHandler(handlers_.begin()->first);
    owners_.clear(); state_ = nullptr; registry_ = nullptr;
}
std::uint64_t FLuaEventBus::AddOwner(std::uint64_t world, std::string context, Sink sink, std::uint64_t scriptOwner) {
    CheckThread(); if (!state_) throw std::logic_error("event VM is unavailable");
    const auto id = nextOwner_++; owners_.emplace(id, Owner{world, std::move(context), std::move(sink), scriptOwner}); return id;
}
void FLuaEventBus::PushTable(lua_State* state, std::uint64_t owner) {
    CheckThread(); if (state != state_ || !owners_.count(owner)) throw std::logic_error("invalid event owner");
    lua_newtable(state);
    auto add = [&](const char* name, lua_CFunction function) {
        lua_pushinteger(state, static_cast<lua_Integer>(id_));
        lua_pushinteger(state, static_cast<lua_Integer>(owner));
        lua_pushcclosure(state, function, 2); lua_setfield(state, -2, name);
    };
    add("On", Protected<On>); add("Off", Protected<Off>); add("Emit", Protected<Emit>);
}
FLuaEventBus& FLuaEventBus::FromUpvalues(lua_State* state, std::uint64_t& owner) {
    const auto id = static_cast<std::uint64_t>(lua_tointeger(state, lua_upvalueindex(1)));
    owner = static_cast<std::uint64_t>(lua_tointeger(state, lua_upvalueindex(2)));
    const auto found = Buses().find(id);
    if (found == Buses().end()) throw std::runtime_error("event service is unavailable");
    auto& bus = *found->second; bus.CheckThread();
    if (!bus.state_ || !bus.owners_.count(owner)) throw std::runtime_error("event owner has ended");
    return bus;
}
int FLuaEventBus::On(lua_State* state) {
    std::uint64_t owner; auto& bus = FromUpvalues(state, owner);
    if (lua_type(state, 1) != LUA_TSTRING || !lua_isfunction(state, 2)) throw std::invalid_argument("Events.On expects a name and function");
    size_t size = 0; const char* name = lua_tolstring(state, 1, &size);
    if (!size) throw std::invalid_argument("event name is empty");
    lua_pushvalue(state, 2); const int reference = luaL_ref(state, LUA_REGISTRYINDEX);
    const auto token = bus.nextToken_++;
    try { bus.handlers_.emplace(token, Handler{owner, std::string(name, size), reference}); }
    catch (...) { luaL_unref(state, LUA_REGISTRYINDEX, reference); throw; }
    lua_pushinteger(state, static_cast<lua_Integer>(token)); return 1;
}
int FLuaEventBus::Off(lua_State* state) {
    std::uint64_t owner; auto& bus = FromUpvalues(state, owner);
    if (!lua_isinteger(state, 1)) throw std::invalid_argument("Events.Off expects a token");
    const auto token = static_cast<std::uint64_t>(lua_tointeger(state, 1));
    const auto found = bus.handlers_.find(token);
    if (found != bus.handlers_.end()) {
        const auto target = bus.owners_.find(found->second.owner);
        if (target != bus.owners_.end() && target->second.world == bus.owners_.at(owner).world) bus.RemoveHandler(token);
    }
    return 0;
}
int FLuaEventBus::Traceback(lua_State* state) {
    const char* message = lua_type(state, 1) == LUA_TSTRING ? lua_tostring(state, 1) : "non-string Lua error";
    luaL_traceback(state, state, message, 1); return 1;
}
int FLuaEventBus::Emit(lua_State* state) {
    std::uint64_t owner; auto& bus = FromUpvalues(state, owner);
    if (lua_type(state, 1) != LUA_TSTRING) throw std::invalid_argument("Events.Emit expects a name");
    size_t size = 0; const char* name = lua_tolstring(state, 1, &size);
    const std::string event(name, size); const auto world = bus.owners_.at(owner).world;
    const int argumentCount = lua_gettop(state) - 1;
    std::vector<std::uint64_t> tokens;
    for (const auto& item : bus.handlers_) {
        const auto target = bus.owners_.find(item.second.owner);
        if (target != bus.owners_.end() && target->second.world == world && item.second.name == event) tokens.push_back(item.first);
    }
    std::sort(tokens.begin(), tokens.end());
    for (auto token : tokens) {
        const auto handler = bus.handlers_.find(token); if (handler == bus.handlers_.end()) continue;
        const auto target = bus.owners_.find(handler->second.owner); if (target == bus.owners_.end()) continue;
        const auto context = target->second.context; const auto sink = target->second.sink;
        if (!lua_checkstack(state, argumentCount + 2)) throw std::runtime_error("cannot grow Lua stack for event");
        lua_pushcfunction(state, Traceback); const int errorHandler = lua_gettop(state);
        lua_rawgeti(state, LUA_REGISTRYINDEX, handler->second.reference);
        for (int i = 0; i < argumentCount; ++i) lua_pushvalue(state, i + 2);
        FLuaExecutionScope execution(target->second.scriptOwner);
        if (lua_pcall(state, argumentCount, 0, errorHandler) != LUA_OK) {
            const char* message = lua_type(state, -1) == LUA_TSTRING ? lua_tostring(state, -1) : "non-string Lua error";
            try { sink(context + " Phase=Events." + event + ": " + message); } catch (...) {}
            lua_pop(state, 1);
        }
        lua_remove(state, errorHandler);
    }
    return 0;
}
