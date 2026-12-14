#include "FGameModuleHost.h"
#include "../Core/FModuleRegistrar.h"
#include "../Core/IGameModule.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <cstdio>

FGameModuleHost::FGameModuleHost() = default;
FGameModuleHost::~FGameModuleHost() { Unload(); }

bool FGameModuleHost::Load(const std::filesystem::path& builtDll) {
    if (library_) return false;
    builtDll_ = builtDll;
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto stamp = fs::last_write_time(builtDll, ec);
    if (ec) return false;
    const fs::path dir = builtDll.parent_path() / L"HotReload";
    fs::create_directories(dir, ec);
    if (ec) return false;
    static std::atomic<unsigned long> sequence{0};
    fs::path copy;
    // Include the process id to avoid another editor's active copies.
    do {
        const uint64_t number = (static_cast<uint64_t>(GetCurrentProcessId()) << 32) | ++sequence;
        copy = dir / (builtDll.stem().wstring() + L"-" + std::to_wstring(number) + L".dll");
    } while (fs::exists(copy, ec) && !ec);
    if (ec || !fs::copy_file(builtDll, copy, fs::copy_options::none, ec)) return false;
    auto pdb = builtDll; pdb.replace_extension(L".pdb");
    auto pdbCopy = copy; pdbCopy.replace_extension(L".pdb");
    if (fs::exists(pdb, ec)) fs::copy_file(pdb, pdbCopy, fs::copy_options::none, ec);
    HMODULE dll = LoadLibraryW(copy.c_str());
    if (!dll) return false;
    auto create = reinterpret_cast<IGameModule* (*)()>(GetProcAddress(dll, "CreateGameModule"));
    if (!create) { FreeLibrary(dll); return false; }
    library_ = dll;
    bool started = false;
    try {
        registrar_ = std::make_unique<FModuleRegistrar>(dll);
        module_ = create();
        if (module_) { module_->Startup(*registrar_); started = true; }
    } catch (...) { /* The exception object must die before the DLL is unloaded. */ }
    if (!started) { Unload(); return false; }
    loadedStamp_ = static_cast<uint64_t>(stamp.time_since_epoch().count());
    return true;
}

void FGameModuleHost::Unload() {
    if (!library_) return;
    if (module_) {
        try { module_->Shutdown(); } catch (...) { std::fprintf(stderr, "[GameModule] Shutdown failed\n"); }
    }
    if (registrar_) registrar_->UnregisterAll();
    delete module_; module_ = nullptr;
    registrar_.reset();
    FreeLibrary(static_cast<HMODULE>(library_));
    library_ = nullptr;
    loadedStamp_ = 0;
}
