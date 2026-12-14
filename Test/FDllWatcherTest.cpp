#include "../Engine/Framework/FDllWatcher.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <cstdio>
int main() {
    namespace fs = std::filesystem;
    const auto path = fs::temp_directory_path() / (L"m4-watcher-" + std::to_wstring(GetCurrentProcessId()) + L".dll");
    { std::ofstream out(path, std::ios::binary); out << "first"; }
    FDllWatcher watcher;
    assert(!watcher.Stable(path));
    Sleep(300);
    { std::ofstream out(path, std::ios::binary | std::ios::app); out << "second"; }
    assert(!watcher.Stable(path));
    Sleep(550);
    assert(watcher.Stable(path));
    HANDLE locked = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    assert(locked != INVALID_HANDLE_VALUE);
    assert(!watcher.Stable(path));
    CloseHandle(locked);
    assert(watcher.Stable(path));
    assert(fs::remove(path));
    assert(!watcher.Stable(path));
    std::puts("FDllWatcher stability: PASS");
}
