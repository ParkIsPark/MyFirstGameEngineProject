#pragma once
#include "../World/UWorldSubsystem.h"
#include "FLuaScriptInstance.h"
#include <memory>
#include <string>
#include <vector>

class AActor;
class ENGINE_API UScriptWorldSubsystem final : public UTickableWorldSubsystem {
public:
    ~UScriptWorldSubsystem() override;
    void Initialize(UWorld& world) override;
    void Deinitialize() override;
    void Tick(float dt) override;
    void OnWorldBeginPlay() override;
    void OnLevelLoaded();
    void OnActorSpawned(AActor& actor);
    void OnActorDestroyed(AActor& actor);
    // Entries are UTF-8 paths relative to Content, with the Scripts/ prefix.
    static std::vector<std::string> LoadSettings();
    static bool SaveSettings(const std::vector<std::string>& paths, bool locked, std::string& error);
    static bool NormalizeEntry(const std::string& value, std::string& normalized, std::string& error);
private:
    struct FEntry { std::filesystem::path path; std::unique_ptr<FLuaScriptInstance> instance; bool tickFailed = false; std::uint64_t failedReloadHash = 0, requireEpoch = 0, failedReloadEpoch = 0; float reloadPoll = 0; };
    std::vector<FEntry> entries_;
};
ENGINE_API void RegisterScriptWorldSubsystem();
