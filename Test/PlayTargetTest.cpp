#include "EditorEngine.h"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
int main() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / ("play-target-test-a-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "bin");
    std::ofstream(root / "Foo.sln") << "test";
    auto target = EditorEngine::ResolvePlayTarget(root / "bin/Foo-Editor.exe");
    assert(target.buildFirst && target.project == "Foo" && fs::path(target.gameExe) == root / "bin/Foo-Game.exe");
    assert(!EditorEngine::ResolvePlayTarget(root / "bin/Test.exe").buildFirst);
    assert(!EditorEngine::ResolvePlayTarget(root / "bin/Missing-Editor.exe").buildFirst);
    if (const char* scratch = std::getenv("PLAY_TARGET_SCRATCH")) {
        fs::path project(scratch);
        auto real = EditorEngine::ResolvePlayTarget(project / "bin" / (project.filename().string() + "-Editor.exe"));
        assert(real.buildFirst && fs::is_regular_file(real.gameExe));
    }
    fs::remove(root / "Foo.sln"); fs::remove(root / "bin"); fs::remove(root);
    std::cout << "PlayTargetTest passed\n";
}
