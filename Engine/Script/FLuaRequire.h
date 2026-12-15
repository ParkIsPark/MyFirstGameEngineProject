#pragma once
#include <cstdint>
#include <memory>
struct lua_State;
class FLuaScriptCache;
class FLuaRequire {
public:
    FLuaRequire(lua_State*, lua_State*, FLuaScriptCache&);
    ~FLuaRequire();
    void Install(lua_State*, int environment, std::uint64_t world, std::uint64_t owner);
    void ClearWorld(std::uint64_t world) noexcept;
    void ClearOwner(std::uint64_t owner) noexcept;
    std::uint64_t RefreshWorld(std::uint64_t world);
    std::uint64_t ProbeInspectionWorld();
    std::uint64_t Epoch(std::uint64_t world) const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
