#include "BuildManager.h"
#include <cassert>
#include <string>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>
#include <cstdlib>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
int main(int argc, char** argv) {
    if (argc > 1) {
        if (std::string(argv[1]) == "-latest") { std::ofstream(std::getenv("G12_DISCOVERY_MARKER")) << "started"; std::this_thread::sleep_for(std::chrono::seconds(2)); }
        return 0;
    }
    BuildManager manager;
    for (int i=0; i<5000; ++i) manager.Append(std::to_string(i));
    auto log = manager.Snapshot();
    assert(log.size() == 4096 && log.front() == "904" && log.back() == "4999");
    manager.Append(std::string(20000, 'x'));
    log = manager.Snapshot();
    assert(log.size() == 4096 && log.back().size() < 16400 && log.back().find("[truncated]") != std::string::npos);
    manager.Clear(); assert(manager.Snapshot().empty());
    manager.Append("[Lua] Path=\"Content/Scripts/Bad.lua\" Content/Scripts/Bad.lua:42: failed");
    const auto structured = manager.SnapshotEntries();
    assert(structured->size() == 1 && structured->front()->scriptPath == "Content/Scripts/Bad.lua" && structured->front()->line == 42);
    assert(structured->front()->channel == BuildManager::LogChannel::Lua && structured->front()->severity == BuildManager::LogSeverity::Error);
    assert(manager.SnapshotEntries() == structured);
    manager.Append("[Editor] WARNING: asset not found");
    const auto appended = manager.SnapshotEntries();
    assert(appended != structured && appended->front() == structured->front() && structured->size() == 1);
    assert(appended->back()->channel == BuildManager::LogChannel::Editor && appended->back()->severity == BuildManager::LogSeverity::Warning);
    manager.Clear();
    assert(manager.SnapshotEntries()->empty() && appended->size() == 2);
    namespace fs=std::filesystem;
    const auto root=fs::temp_directory_path() / ("build-manager-discovery-"+std::to_string(GetCurrentProcessId()));
    const auto installer=root / "Microsoft Visual Studio/Installer"; fs::create_directories(installer);
    wchar_t exe[MAX_PATH]; assert(GetModuleFileNameW(nullptr,exe,MAX_PATH));
    fs::copy_file(exe,installer / "vswhere.exe",fs::copy_options::overwrite_existing);
    const auto marker=root / "marker"; _putenv_s("G12_DISCOVERY_MARKER",marker.string().c_str());
    const std::string oldX86=std::getenv("ProgramFiles(x86)") ? std::getenv("ProgramFiles(x86)") : "";
    _putenv_s("ProgramFiles(x86)",root.string().c_str());
    const auto configured=root / "configured.ini";
    { std::ofstream ini(configured); ini << "[Build]\nMSBuildPath=" << fs::path(exe).string() << "\n"; }
    manager.Start("fixture.sln","Debug","",configured.string());
    while(!manager.Done()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(manager.Succeeded() && !fs::exists(marker));
    const auto start=std::chrono::steady_clock::now();
    manager.Start("fixture.sln","Debug","",(root / "missing.ini").string());
    assert(std::chrono::steady_clock::now()-start<std::chrono::seconds(1));
    while(!manager.Done()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(fs::exists(marker));
    _putenv_s("ProgramFiles(x86)",oldX86.c_str()); _putenv_s("G12_DISCOVERY_MARKER","");
    fs::remove(marker); fs::remove(configured); fs::remove(installer / "vswhere.exe");
    fs::remove(installer); fs::remove(installer.parent_path()); fs::remove(root);
}
