#pragma once

#include "FLuaScriptAsset.h"
#include "FLuaProperties.h"
#include <functional>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct lua_State;
class UScriptSubsystem;
void InstallLuaCoroutineGuard(lua_State* state);
std::uint64_t CurrentLuaExecutionOwner() noexcept;
struct FLuaExecutionScope {
    explicit FLuaExecutionScope(std::uint64_t owner);
    ~FLuaExecutionScope();
    FLuaExecutionScope(const FLuaExecutionScope&)=delete;
};

// Owns registry references on the subsystem VM. Shutdown invalidates outstanding
// handles before closing Lua; subsequent lifecycle calls fail safely.
class FLuaScriptInstance
{
public:
    ~FLuaScriptInstance();
    FLuaScriptInstance(const FLuaScriptInstance&) = delete;
    FLuaScriptInstance& operator=(const FLuaScriptInstance&) = delete;
    bool BeginPlay() noexcept;
    bool Tick(float deltaSeconds) noexcept;
    void AdvanceTimers(float deltaSeconds) noexcept { TickCoroutines(deltaSeconds); }
    void EndPlay() noexcept;
    bool OnStart() noexcept;
    bool OnLevelLoaded() noexcept;
    bool OnActorSpawned(const std::function<void(lua_State*)>& pushActor) noexcept;
    bool OnActorDestroyed(const std::function<void(lua_State*)>& pushActor) noexcept;
    bool OnHit(const std::function<void(lua_State*)>& pushActor) noexcept;
    bool HasFunction(std::string_view name) const;
    const std::shared_ptr<const FLuaScriptAsset>& Asset() const noexcept { return asset_; }
    const FLuaProperties& DefaultProperties() const noexcept { return defaultProperties_; }

private:
    friend class UScriptSubsystem;
    FLuaScriptInstance(UScriptSubsystem* owner, lua_State* state,
        std::shared_ptr<const FLuaScriptAsset> asset, std::string diagnosticOwner,
        std::function<void(std::string_view)> errorSink, bool worldSubsystem,
        std::function<void(lua_State*)> actorPusher, FLuaProperties overrides);
    bool Initialize(int safeGlobals);
    void Release() noexcept;
    bool Call(int callback, const char* phase, bool hasDelta, float delta) noexcept;
    bool CallActor(int callback, const char* phase, const std::function<void(lua_State*)>& pushActor) noexcept;
    bool StartCoroutine(int callback, const char* phase, bool hasDelta, float delta, const std::function<void(lua_State*)>* pushActor) noexcept;
    bool ResumeCoroutine(int threadRef, int args, const char* phase) noexcept;
    bool TickCoroutines(float delta) noexcept;
    void CancelTickCoroutines() noexcept;
    void CancelCoroutines() noexcept;
    static int Wait(lua_State* state);
    static int TimerAfter(lua_State* state);
    static int PrepareCoroutine(lua_State* state);
    void Report(const char* phase, const char* detail) noexcept;
    static int InitializeProtected(lua_State* state);

    UScriptSubsystem* owner_;
    lua_State* state_;
    std::shared_ptr<const FLuaScriptAsset> asset_;
    std::string diagnosticOwner_;
    std::string diagnosticContext_;
    std::function<void(std::string_view)> errorSink_;
    int environment_ = -2; // LUA_NOREF, kept private to preserve ownership.
    int self_ = -2;
    std::uint64_t eventOwner_ = 0;
    std::uint64_t worldId_ = 0;
    std::uint64_t schedulerId_ = 0;
    struct FCoroutine { int reference; float remaining; std::string phase; };
    std::vector<FCoroutine> coroutines_;
    std::vector<int> idleThreads_;
    FLuaProperties defaultProperties_, propertyOverrides_;
    bool cancelling_ = false;
    bool inspection_ = false;
    bool worldSubsystem_ = false;
    bool actorTable_ = false;
    std::function<void(lua_State*)> actorPusher_;
    int callbacks_[7] = {-2, -2, -2, -2, -2, -2, -2};
};
