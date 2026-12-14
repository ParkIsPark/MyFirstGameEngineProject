#pragma once
#include "../Core/EngineAPI.h"
#include <cstdint>
#include <filesystem>
#include <memory>

class IGameModule;
class FModuleRegistrar;

// The caller must destroy every object created by the module before Unload.
class ENGINE_API FGameModuleHost {
public:
    FGameModuleHost();
    ~FGameModuleHost();
    FGameModuleHost(const FGameModuleHost&) = delete;
    FGameModuleHost& operator=(const FGameModuleHost&) = delete;
    bool Load(const std::filesystem::path& builtDll);
    void Unload();
    uint64_t LoadedStamp() const { return loadedStamp_; }
private:
    void* library_ = nullptr;
    IGameModule* module_ = nullptr;
    std::unique_ptr<FModuleRegistrar> registrar_;
    uint64_t loadedStamp_ = 0;
};
