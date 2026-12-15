#pragma once
#include "../Core/EngineAPI.h"
#include <cstdint>
#include <filesystem>
#include <memory>

class EditorEngine;
class IGameModule;
class FModuleRegistrar;
class FWidgetApplication;

// The caller must destroy every object created by the module before Unload.
class ENGINE_API FGameModuleHost {
public:
    FGameModuleHost();
    ~FGameModuleHost();
    FGameModuleHost(const FGameModuleHost&) = delete;
    FGameModuleHost& operator=(const FGameModuleHost&) = delete;
    bool Load(const std::filesystem::path& builtDll);
    static void ScavengeCopies(const std::filesystem::path& builtDll);
    void Unload();
    enum class EReloadResult { Unchanged, Reloaded, BuildFailed, LoadFailed };
#ifndef GAME_BUILD
    EReloadResult ReloadIfChanged(EditorEngine& editor);
#endif
    uint64_t LoadedStamp() const { return loadedStamp_; }
    const std::filesystem::path& BuiltDll() const { return builtDll_; }
    const std::string& LastError() const { return lastError_; }
    FModuleHandle Owner() const { return library_; }
private:
    friend class EditorEngine;
    bool Prepare(const std::filesystem::path& builtDll);
    bool ActivatePrepared(FWidgetApplication* editorViewport = nullptr);
    void DiscardPrepared();
    void* preparedLibrary_ = nullptr;
    void* preparedCreate_ = nullptr;
    uint64_t preparedStamp_ = 0;
    uintmax_t preparedSize_ = 0, loadedSize_ = 0;
    std::filesystem::path preparedCopy_, activeCopy_;
    void* library_ = nullptr;
    IGameModule* module_ = nullptr;
    std::unique_ptr<FModuleRegistrar> registrar_;
    uint64_t loadedStamp_ = 0;
    uint64_t attemptedStamp_ = 0;
    uint64_t reloadAttempts_ = 0;
    uintmax_t attemptedSize_ = 0;
    std::filesystem::path builtDll_;
    std::string lastError_;
};
