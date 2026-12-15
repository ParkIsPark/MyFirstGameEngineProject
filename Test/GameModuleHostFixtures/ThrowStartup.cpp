#include "../../Engine/Core/IGameModule.h"
#include "../../Engine/Core/FModuleRegistrar.h"
#include "../../Engine/UI/FWidgetApplication.h"
#include "../../Engine/UI/UButton.h"
#include <cstdio>
#include <memory>
#include <stdexcept>
static bool moduleAlive = false;
class UCandidateWidget : public UButton {
public:
    ~UCandidateWidget() override { std::puts(moduleAlive ? "[Fixture] candidate widget destroyed before shutdown" : "[Fixture] candidate widget destroyed after shutdown"); }
};
class FThrowingStartup : public IGameModule {
public:
    void Startup(FModuleRegistrar& registrar) override {
        moduleAlive = true;
        if (auto* viewport = registrar.EditorViewport()) viewport->AddToViewport(std::make_shared<UCandidateWidget>());
        throw std::runtime_error("startup fixture");
    }
    void Shutdown() override { moduleAlive = false; }
};
IMPLEMENT_GAME_MODULE(FThrowingStartup)
