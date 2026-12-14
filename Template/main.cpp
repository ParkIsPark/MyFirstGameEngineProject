#include <memory>
#include <string>
#include "GameEngine.h"
#include "FEngineLoop.h"
#include "IGameModule.h"
#include "FModuleRegistrar.h"
IGameModule* CreateGameModuleStatic();
int main(int argc, char** argv) {
    FModuleRegistrar registrar(GetStaticGameModuleOwner());
    std::unique_ptr<IGameModule> module(CreateGameModuleStatic());
    if (!module) return 1;
    module->Startup(registrar);
    int result;
    {
        std::string world;
        for (int i=1; i+1<argc; ++i) if (std::string(argv[i]) == "--game") world=argv[i+1];
        GameEngine game(world);
        result = game.Init(1280, 720, "__PROJECT_NAME__") ? GuardedMain(game, argc, argv, "__PROJECT_NAME__.proj") : 1;
    }
    module->Shutdown(); registrar.UnregisterAll();
    return result;
}
