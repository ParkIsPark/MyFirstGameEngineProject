#include <memory>
#include <string>
#include <set>
#include <cstdio>
#include "UWorld.h"
#include "UScene.h"
#include "AActor.h"
#include "FWorldSerializer.h"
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
    for (int i=1; i+1<argc; ++i) if (std::string(argv[i]) == "--verify-engine-types") {
        const char* actorTypes[] = {"Actor", "Light", "PostProcessVolume"};
        const char* componentTypes[] = {"Scene", "Mesh", "PointLight", "DirectionalLight", "EnvLight", "ScriptComponent", "PostProcessComponent"};
        bool ok = true;
        for (const char* type : actorTypes) ok = ok && FActorFactory::Has(type);
        for (const char* type : componentTypes) ok = ok && FComponentFactory::Has(type);
        {
            std::unique_ptr<UWorld> world(FWorldSerializer::LoadFromFile(argv[i+1]));
            std::set<std::string> actors, components;
            if (!world) ok = false;
            else for (auto* actor : world->GetScene().Actors) {
                actors.insert(actor->TypeName());
                ok = ok && actor->unknownTypeName.empty();
                for (const auto& component : actor->Components()) {
                    components.insert(std::string(component->TypeName()));
                    ok = ok && !component->unknownTypePlaceholder;
                }
            }
            for (const char* type : actorTypes) ok = ok && actors.count(type) != 0;
            for (const char* type : componentTypes) ok = ok && components.count(type) != 0;
        }
        module->Shutdown(); registrar.UnregisterAll();
        std::puts(ok ? "Engine game type registration: PASS" : "Engine game type registration: FAILED");
        return ok ? 0 : 1;
    }
    int result;
    {
        std::string world;
        for (int i=1; i+1<argc; ++i) if (std::string(argv[i]) == "--game") world=argv[i+1];
        GameEngine game(world);
        for (int i=1; i<argc; ++i) if (std::string(argv[i]) == "--demo-hud") game.SetDemoHUD(true);
        result = game.Init(1280, 720, "__PROJECT_NAME__") ? GuardedMain(game, argc, argv, "__PROJECT_NAME__.proj") : 1;
    }
    module->Shutdown(); registrar.UnregisterAll();
    return result;
}
