#pragma once
#include "../Core/EngineAPI.h"

#include "../Framework/USubsystem.h"
#include "FLuaBindingRegistry.h"
#include "FLuaScriptCache.h"
#include "FLuaRequire.h"
#include "FLuaScriptInstance.h"
#include "FLuaEventBus.h"
#include <set>
#include <string_view>

using FLuaLogSink = std::function<void(std::string_view)>;
struct FLuaCoreState {
    FLuaLogSink log;
    std::function<bool()> isGameThread;
    float delta = 0;
    double now = 0;
};

// Engine-owned VM. State() is borrowed by internal script services only;
// callers must not close it or retain it past Shutdown().
class ENGINE_API UScriptSubsystem final : public USubsystem
{
public:
    explicit UScriptSubsystem(FLuaLogSink logSink = {});
    ~UScriptSubsystem() override;
    UScriptSubsystem(const UScriptSubsystem&) = delete;
    UScriptSubsystem& operator=(const UScriptSubsystem&) = delete;

    void Init() override;
    void Shutdown() override;
    FLuaBindingRegistry& Bindings();
    lua_State* State() const noexcept;
    void SetProjectRoot(std::filesystem::path projectRoot);
    void SetLogSink(FLuaLogSink sink);
    std::shared_ptr<const FLuaScriptAsset> LoadScriptAsset(const std::filesystem::path& path);
    std::unique_ptr<FLuaScriptInstance> CreateScriptInstance(
        const std::filesystem::path& path, std::string diagnosticOwner,
        std::function<void(lua_State*)> actorPusher = {}, std::uint64_t worldId = 0, const FLuaProperties& properties = {});
    std::unique_ptr<FLuaScriptInstance> CreateWorldScriptInstance(const std::filesystem::path& path, std::uint64_t worldId = 0);
    std::shared_ptr<const FLuaScriptAsset> CachedScriptAsset(const std::filesystem::path& path) const;
    std::uint64_t ScriptRefreshCount() const noexcept { return cache_ ? cache_->RefreshCount() : 0; }
    void ClearScriptCache();
    std::shared_ptr<const FLuaScriptAsset> RefreshScriptAsset(const std::filesystem::path& path);
    bool ProbeScriptRevision(const std::filesystem::path& path, FLuaSourceRevision& revision) const noexcept;
    std::uint64_t ProbeInspectionModules() noexcept;
    void ClearRequireWorld(std::uint64_t world) noexcept;
    std::uint64_t RefreshRequireWorld(std::uint64_t world) noexcept;
    std::uint64_t RequireEpoch(std::uint64_t world) const noexcept;
    bool InspectProperties(const std::filesystem::path& path, FLuaProperties& defaults);
    void ResetTime() noexcept { coreState_->delta = 0; coreState_->now = 0; }
    void AdvanceTime(float delta) noexcept { coreState_->delta = delta; coreState_->now += delta; }
    std::weak_ptr<FLuaCoreState> CoreState() const noexcept { return coreState_; }
    void SetWorldTokenResolver(std::function<std::uint64_t(std::uint64_t)> resolver) { worldTokenResolver_ = std::move(resolver); }
    void SetGameThreadCheck(std::function<bool()> check) { coreState_->isGameThread=check; events_.SetThreadCheck(std::move(check)); }
    using FInstanceBinder = std::function<void(lua_State*, lua_State*, std::uint64_t, std::uint64_t, const std::filesystem::path&, const std::string&, const FLuaLogSink&)>;
    void SetInstanceBinder(FInstanceBinder binder, std::function<void(std::uint64_t)> cleanup) { instanceBinder_ = std::move(binder); instanceCleanup_ = std::move(cleanup); }

private:
    friend class FLuaScriptInstance;
    static int Log(lua_State* state);
    void ReportInitFailure(std::string_view detail) noexcept;
    std::unique_ptr<FLuaScriptInstance> CreateInstance(const std::filesystem::path& path, std::string diagnosticOwner, bool worldSubsystem, std::function<void(lua_State*)> actorPusher = {}, std::uint64_t worldId = 0, const FLuaProperties& properties = {}, bool inspection = false);

    FLuaBindingRegistry bindings_;
    std::function<std::uint64_t(std::uint64_t)> worldTokenResolver_;
    FInstanceBinder instanceBinder_;
    std::function<void(std::uint64_t)> instanceCleanup_;
    FLuaEventBus events_;
    std::shared_ptr<FLuaCoreState> coreState_;
    FLuaLogSink logSink_;
    lua_State* state_ = nullptr;
    std::filesystem::path projectRoot_ = ".";
    std::unique_ptr<FLuaScriptCache> cache_;
    std::unique_ptr<FLuaRequire> require_;
    std::set<FLuaScriptInstance*> instances_;
    int safeGlobals_ = -2;
    // Private, never executed or exposed: one scratch stack for allocation-free
    // registry cleanup. This is a thread of state_'s VM, not another Lua VM.
    lua_State* registryState_ = nullptr;
    int registryThread_ = -2;
};
