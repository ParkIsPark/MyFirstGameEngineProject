#pragma once
#include "../World/UWorldSubsystem.h"
#include "../Core/Reflection/FClassInfo.h"
#include <memory>
#include <string>
#include <typeinfo>
#include <vector>
#include <variant>

struct FWorldSubsystemSettingValue {
    std::string name;
    EPropType type;
    std::variant<float, int, bool, glm::vec3, glm::vec4, std::string> value;
};
using FWorldSubsystemSettingsSnapshot = std::vector<FWorldSubsystemSettingValue>;

struct FWorldSubsystemType {
    std::string name;
    FModuleHandle owner;
    UWorldSubsystem* (*create)();
};
class ENGINE_API FWorldSubsystemCollection {
public:
    explicit FWorldSubsystemCollection(UWorld& world);
    ~FWorldSubsystemCollection();
    FWorldSubsystemCollection(const FWorldSubsystemCollection&) = delete;
    static void Register(const char* name, FModuleHandle owner, UWorldSubsystem* (*factory)());
    static void UnregisterModule(FModuleHandle owner);
    static void RefreshAll();
    static std::vector<FWorldSubsystemType> Types();
    static void ApplySettings(const std::string& name, UWorldSubsystem& instance);
    static bool SaveSettings(const std::string& name, UWorldSubsystem& instance);
    static FWorldSubsystemSettingsSnapshot SnapshotSettings(const std::string& name, UWorldSubsystem& instance);
    static bool RestoreSettings(const std::string& name, UWorldSubsystem& instance, const FWorldSubsystemSettingsSnapshot& snapshot);
    void Initialize(EWorldKind kind);
    bool IsInitialized() const noexcept { return initialized_; }
    void InitializeAgain() { Initialize(kind_); }
    void BeginPlay();
    void Tick(float dt);
    void Clear() noexcept;
    UWorldSubsystem* Find(const std::type_info& type) const;
    const std::vector<std::unique_ptr<UWorldSubsystem>>& Instances() const { return instances_; }
private:
    void RemoveOwner(FModuleHandle owner) noexcept;
    void Populate();
    UWorld& world_;
    std::vector<std::unique_ptr<UWorldSubsystem>> instances_;
    std::vector<FModuleHandle> owners_;
    std::vector<std::string> names_;
    std::vector<bool> tickEnabled_;
    std::vector<FWorldSubsystemType> rejected_;
    bool initialized_ = false;
    EWorldKind kind_ = EWorldKind::Game;
};
