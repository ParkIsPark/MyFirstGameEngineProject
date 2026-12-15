#include "EditorEngine.h"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#ifdef NDEBUG
#error PlayTargetTest requires assertions enabled
#endif
int main() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / ("play-target-test-a-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto snapshot = MakePlaySnapshotPath(root / "Content", 123, 456);
    assert(snapshot == fs::absolute(root) / "Saved/PlaySessions/session-123-456.world");
    assert(snapshot != MakePlaySnapshotPath(root / "Content", 123, 457));
    assert(MakePlayWindowArguments(snapshot.string(), true, false).find(snapshot.string()) != std::string::npos);
    fs::create_directories(snapshot.parent_path()); std::ofstream(snapshot) << "temporary snapshot";
    std::string cleanupError;
    const bool removed=DeleteEditorPlaySnapshot(root / "Content",snapshot,cleanupError);
    assert(removed && !fs::exists(snapshot));
    std::ofstream(root / "outside.world") << "keep";
    const bool rejected=DeleteEditorPlaySnapshot(root / "Content",root / "outside.world",cleanupError);
    assert(!rejected && fs::exists(root / "outside.world"));
    fs::remove(root / "outside.world"); fs::remove(snapshot.parent_path()); fs::remove(snapshot.parent_path().parent_path());
    fs::create_directories(root / "bin");
    std::ofstream(root / "Foo.sln") << "test";
    auto target = EditorEngine::ResolvePlayTarget(root / "bin/Foo-Editor.exe");
    assert(target.buildFirst && target.project == "Foo" && fs::path(target.gameExe) == root / "bin/Foo-Game.exe");
    assert(!EditorEngine::ResolvePlayTarget(root / "bin/Test.exe").buildFirst);
    assert(EditorEngine::ResolvePlayTarget(root / "bin/Test.exe").gameExe.empty());
    auto single=EditorEngine::ResolvePlayTarget(root / "bin/Test.exe",true);
    assert(!single.buildFirst && fs::path(single.gameExe)==root / "bin/Test.exe");
    assert(!EditorEngine::ResolvePlayTarget(root / "bin/Missing-Editor.exe").buildFirst);
    assert(EditorEngine::ResolvePlayTarget(root / "bin/Missing-Editor.exe").gameExe.empty());
    std::ofstream(root / "bin/Missing-Game.exe") << "existing game";
    auto standalone=EditorEngine::ResolvePlayTarget(root / "bin/Missing-Editor.exe");
    assert(!standalone.buildFirst && standalone.project=="Missing" && fs::path(standalone.gameExe)==root / "bin/Missing-Game.exe");
    fs::remove(root / "bin/Missing-Game.exe");
    std::ofstream(root / "Project.ini") << "[Project]\nName = Foo\n";
    auto renamed = EditorEngine::ResolvePlayTarget(root / "bin/RenamedLauncher.exe");
    assert(renamed.buildFirst && renamed.project == "Foo" && fs::path(renamed.gameExe) == root / "bin/Foo-Game.exe");
    const fs::path korean = root / fs::path(L"\ud55c\uae00");
    fs::create_directories(korean / "bin");
    std::ofstream(korean / "Project.ini") << "[Project]\nName = Foo\n";
    std::ofstream(korean / "Foo.sln") << "test";
    const auto unicode = EditorEngine::ResolvePlayTarget(korean / "bin/Foo-Editor.exe");
    assert(unicode.buildFirst && unicode.solutionPath == korean / "Foo.sln");
    fs::remove(korean / "Project.ini"); fs::remove(korean / "Foo.sln"); fs::remove(korean / "bin"); fs::remove(korean);
    if (const char* scratch = std::getenv("PLAY_TARGET_SCRATCH")) {
        fs::path project(scratch);
        auto real = EditorEngine::ResolvePlayTarget(project / "bin" / (project.filename().string() + "-Editor.exe"));
        assert(real.buildFirst && fs::is_regular_file(real.gameExe));
    }
    fs::remove(root / "Project.ini"); fs::remove(root / "Foo.sln"); fs::remove(root / "bin"); fs::remove(root);
    std::cout << "PlayTargetTest passed\n";
}
