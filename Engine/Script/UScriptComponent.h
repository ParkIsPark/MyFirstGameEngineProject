#pragma once
#include "../Core/EngineAPI.h"

#include "../World/UActorComponent.h"
#include "FLuaProperties.h"
#include "FLuaScriptAsset.h"
#include <filesystem>
#include <memory>

class FArchive;
class UWorld;
class UScriptSubsystem;
class FLuaScriptInstance;
class AActor;

// Explicit loader registration keeps the concrete component object reachable
// when a consumer links the engine as a static library.
void RegisterScriptComponentType();

// Serializable Actor attachment selecting one project-relative Lua asset.
// The VM belongs to UScriptSubsystem; this attachment owns its runtime handle.
class ENGINE_API UScriptComponent final : public UActorComponent
{
public:
    UScriptComponent();
    ~UScriptComponent() override;
    UScriptComponent(const UScriptComponent& other);
    UScriptComponent& operator=(const UScriptComponent&) = delete;
    std::string_view TypeName() const override { return "ScriptComponent"; }
    const std::filesystem::path& ScriptPath() const noexcept { return scriptPath_; }
    void SetScriptPath(std::filesystem::path projectRelativePath);
    void ClearScriptPath() noexcept;
    const FLuaProperties& Properties() const noexcept { return properties_; }
    FLuaProperties& EditProperties() noexcept { return properties_; }
    const FLuaProperties& PropertyDefaults() const noexcept { return propertyDefaults_; }
    bool RefreshEditorProperties(UScriptSubsystem& subsystem);
    void Serialize(FArchive& ar) override;
    void BeginPlay() noexcept override;
    void Tick(float deltaSeconds) noexcept override;
    void EndPlay() noexcept override;
    bool RequiresEndPlay() const noexcept override { return subsystem_ != nullptr || begun_; }

private:
    friend class UWorld;
    void ConfigureRuntime(UScriptSubsystem* subsystem) noexcept;
    void OnHit(AActor& other) noexcept;
    void TryHotReload() noexcept;
    std::filesystem::path scriptPath_;
    FLuaProperties properties_, propertyDefaults_;
    bool propertiesAttempted_ = false;
    bool propertiesValid_ = false;
    FLuaSourceRevision attemptedRevision_{};
    std::uint64_t attemptedInspectionEpoch_ = 0;
    UScriptSubsystem* subsystem_ = nullptr;
    std::unique_ptr<FLuaScriptInstance> instance_;
    bool attempted_ = false;
    bool begun_ = false;
    bool tickFailed_ = false;
    std::uint64_t failedReloadHash_ = 0;
    std::uint64_t requireEpoch_ = 0, failedReloadEpoch_ = 0;
    float reloadPoll_ = 0;
    bool callbackActive_ = false;
    bool stopRequested_ = false;
};
