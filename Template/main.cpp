// main.cpp -- entry point for a project built on MyFirstGameEngine.
//
// One entry point, two configuration-distinct executables:
//   * EDITOR build  (no GAME_BUILD)  -> opens the ImGui editor on this project.
//   * GAME   build  (GAME_BUILD set) -> boots straight into the standalone game.
// Either build also honors `--game [world]` on the command line, so the editor's
// "Play (Window)" can spawn this same exe as a standalone game window.
//
// The boot reads <name>.proj -> Setting/DefaultEngine.ini -> Content/<StartupWorld>
// (Engine::Run wires this); GAME_BUILD selects the Game-only compilation.

#include <string>
#include <vector>
#include "EditorEngine.h"
#include "GameEngine.h"
#include "FEngineLoop.h"

static const char* kProj = "__PROJECT_NAME__.proj";

int main(int argc, char** argv)
{
    std::vector<char*> filtered;
    filtered.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i)
        if (i == 0 || (std::string(argv[i]).rfind("--rhi=", 0) != 0 &&
                       std::string(argv[i]).rfind("--capture=", 0) != 0 &&
                       std::string(argv[i]).rfind("--vk-capture=", 0) != 0 &&
                       std::string(argv[i]) != "--vulkan-force-unavailable")) filtered.push_back(argv[i]);
    argc = static_cast<int>(filtered.size());
    filtered.push_back(nullptr);
    argv = filtered.data();
    const std::string arg = (argc > 1) ? argv[1] : "";

    // Explicit standalone game request (editor Play-in-new-window spawns this).
    if (arg == "--game")
    {
        GameEngine game((argc > 2) ? argv[2] : "");   // ""=boot StartupWorld from .proj
        if (!game.Init(1280, 720, "__PROJECT_NAME__")) return -1;
        return GuardedMain(game, argc, argv, kProj);
    }

#ifdef GAME_BUILD
    // Packaged game: double-click -> play.
    GameEngine game("");
    if (!game.Init(1280, 720, "__PROJECT_NAME__")) return -1;
    return GuardedMain(game, argc, argv, kProj);
#else
    // Editor build: author the project.
    EditorEngine editor;
    if (!editor.Init(1280, 800, "__PROJECT_NAME__ Editor")) return -1;
    return GuardedMain(editor, argc, argv, kProj);
#endif
}
