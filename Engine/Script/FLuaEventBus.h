#pragma once
#include "../Core/EngineAPI.h"
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <unordered_map>

struct lua_State;

// One bus per script service. Owners identify individual script instances;
// events are scoped to their world and no native pointers are stored in Lua.
class ENGINE_API FLuaEventBus {
public:
    using Sink = std::function<void(std::string_view)>;
    FLuaEventBus();
    ~FLuaEventBus();
    FLuaEventBus(const FLuaEventBus&) = delete;
    FLuaEventBus& operator=(const FLuaEventBus&) = delete;
    void Bind(lua_State* state, lua_State* registry);
    void Reset() noexcept;
    std::uint64_t AddOwner(std::uint64_t world, std::string context, Sink sink, std::uint64_t scriptOwner = 0);
    void RemoveOwner(std::uint64_t owner) noexcept;
    // Pushes an owner-bound Events table inside an existing protected Lua call.
    void PushTable(lua_State* state, std::uint64_t owner);
    void SetThreadCheck(std::function<bool()> check) { threadCheck_ = std::move(check); }
private:
    struct Owner { std::uint64_t world; std::string context; Sink sink; std::uint64_t scriptOwner; };
    struct Handler { std::uint64_t owner; std::string name; int reference; };
    static int On(lua_State* state);
    static int Off(lua_State* state);
    static int Emit(lua_State* state);
    static FLuaEventBus& FromUpvalues(lua_State* state, std::uint64_t& owner);
    static int Traceback(lua_State* state);
    void CheckThread() const;
    void RemoveHandler(std::uint64_t token) noexcept;
    std::uint64_t id_ = 0, nextOwner_ = 1, nextToken_ = 1;
    lua_State* state_ = nullptr;
    lua_State* registry_ = nullptr;
    std::thread::id thread_;
    std::function<bool()> threadCheck_;
    std::unordered_map<std::uint64_t, Owner> owners_;
    std::unordered_map<std::uint64_t, Handler> handlers_;
};
