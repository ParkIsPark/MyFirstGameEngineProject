#include "FGameModuleHost.h"
#include "../Core/FModuleRegistrar.h"
#include "../Core/IGameModule.h"
#include "FWorldSubsystemCollection.h"
#include "../UI/FWidgetApplication.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <exception>

namespace {
void RemoveCopy(const std::filesystem::path& copy) {
    if (copy.empty()) return;
    std::error_code ec;
    const bool exists = std::filesystem::exists(copy, ec);
    if (!ec && (!exists || (std::filesystem::remove(copy, ec) && !ec))) {
        auto pdb = copy; pdb.replace_extension(L".pdb");
        std::filesystem::remove(pdb, ec);
        std::filesystem::remove(copy.parent_path(), ec);
    }
}
}
FGameModuleHost::FGameModuleHost() = default;
FGameModuleHost::~FGameModuleHost() { Unload(); DiscardPrepared(); }

bool FGameModuleHost::Prepare(const std::filesystem::path& builtDll) {
    DiscardPrepared();
    lastError_.clear();
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto stamp = fs::last_write_time(builtDll, ec);
    if (ec) { lastError_ = "reading DLL timestamp: " + ec.message(); return false; }
    const auto size = fs::file_size(builtDll, ec);
    if (ec || size == 0) { lastError_ = ec ? "reading DLL size: " + ec.message() : "DLL is empty"; return false; }
    HANDLE probe = CreateFileW(builtDll.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (probe == INVALID_HANDLE_VALUE) { lastError_ = "opening source DLL (Windows error " + std::to_string(GetLastError()) + ")"; return false; }
    CloseHandle(probe);
    const fs::path base = (builtDll_.empty() ? builtDll.parent_path() : builtDll_.parent_path()) / L"HotReload";
    fs::create_directories(base, ec);
    if (ec) { lastError_ = "creating HotReload directory: " + ec.message(); return false; }
    static std::atomic<unsigned long> sequence{0};
    fs::path dir;
    do {
        const uint64_t number = (static_cast<uint64_t>(GetCurrentProcessId()) << 32) | ++sequence;
        dir = base / std::to_wstring(number);
    } while (!fs::create_directory(dir, ec) && !ec);
    if (ec) { lastError_ = "creating copy directory: " + ec.message(); return false; }
    const fs::path copy = dir / builtDll.filename();
    preparedCopy_ = copy;
    if (!fs::copy_file(builtDll, copy, fs::copy_options::none, ec) || ec) { lastError_ = "copying DLL: " + ec.message(); DiscardPrepared(); return false; }
    const auto after = fs::last_write_time(builtDll, ec);
    if (ec || after != stamp || fs::file_size(builtDll, ec) != size || ec || fs::file_size(copy, ec) != size || ec) { lastError_ = "DLL changed while copying"; DiscardPrepared(); return false; }
    auto pdb = builtDll; pdb.replace_extension(L".pdb");
    auto pdbCopy = copy; pdbCopy.replace_extension(L".pdb");
    if (fs::exists(pdb, ec)) fs::copy_file(pdb, pdbCopy, fs::copy_options::none, ec);
    HMODULE dll = LoadLibraryW(copy.c_str());
    if (!dll) { lastError_ = "LoadLibraryW (Windows error " + std::to_string(GetLastError()) + ")"; DiscardPrepared(); return false; }
    auto create = GetProcAddress(dll, "CreateGameModule");
    if (!create) { lastError_ = "CreateGameModule entry point missing"; FreeLibrary(dll); DiscardPrepared(); return false; }
    preparedLibrary_ = dll;
    preparedCreate_ = reinterpret_cast<void*>(create);
    preparedStamp_ = static_cast<uint64_t>(stamp.time_since_epoch().count());
    preparedSize_ = size;
    return true;
}

void FGameModuleHost::DiscardPrepared() {
    if (preparedLibrary_) FreeLibrary(static_cast<HMODULE>(preparedLibrary_));
    preparedLibrary_ = nullptr; preparedCreate_ = nullptr; preparedStamp_ = 0; preparedSize_ = 0;
    RemoveCopy(preparedCopy_); preparedCopy_.clear();
}

bool FGameModuleHost::ActivatePrepared(FWidgetApplication* editorViewport) {
    if (!preparedLibrary_ || library_) return false;
    library_ = preparedLibrary_; preparedLibrary_ = nullptr;
    auto create = reinterpret_cast<IGameModule* (*)()>(preparedCreate_); preparedCreate_ = nullptr;
    activeCopy_ = std::move(preparedCopy_); preparedCopy_.clear();
    const auto stamp = preparedStamp_; const auto size = preparedSize_; preparedStamp_ = 0; preparedSize_ = 0;
    bool started = false;
    try {
        registrar_ = std::make_unique<FModuleRegistrar>(library_, editorViewport);
        module_ = create();
        if (module_) { module_->Startup(*registrar_); started = true; }
    } catch (const std::exception& error) { lastError_ = std::string("Startup exception: ") + error.what(); }
    catch (...) { lastError_ = "Startup threw an unknown exception"; }
    // Exception metadata must remain mapped until after the handlers exit.
    if (!started) { if (lastError_.empty()) lastError_ = "CreateGameModule returned null"; if (editorViewport) { editorViewport->ClearViewport(); *editorViewport = FWidgetApplication{}; } Unload(); return false; }
    FWorldSubsystemCollection::RefreshAll();
    loadedStamp_ = stamp; loadedSize_ = size;
    return true;
}

bool FGameModuleHost::Load(const std::filesystem::path& builtDll) {
    if (library_) return false;
    builtDll_ = builtDll;
    return Prepare(builtDll) && ActivatePrepared();
}

void FGameModuleHost::Unload() {
    if (!library_) return;
    FWorldSubsystemCollection::UnregisterModule(library_);
    if (module_) {
        try { module_->Shutdown(); } catch (...) { std::fprintf(stderr, "[GameModule] Shutdown failed\n"); }
    }
    if (registrar_) registrar_->UnregisterAll();
    delete module_; module_ = nullptr;
    registrar_.reset();
    FreeLibrary(static_cast<HMODULE>(library_));
    library_ = nullptr;
    loadedStamp_ = 0; loadedSize_ = 0;
    RemoveCopy(activeCopy_); activeCopy_.clear();
}
