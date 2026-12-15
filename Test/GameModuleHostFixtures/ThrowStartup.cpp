#include "../../Engine/Core/IGameModule.h"
#include "../../Engine/Core/FModuleRegistrar.h"
#include "../../Engine/UI/FWidgetApplication.h"
#include "../../Engine/UI/UButton.h"
#include <cstdio>
#include <memory>
#include <stdexcept>
class UCandidateWidget : public UButton {
public:
    ~UCandidateWidget() override { std::puts("[Fixture] candidate widget destroyed"); }
};
class FThrowingStartup : public IGameModule {
public:
    void Startup(FModuleRegistrar& registrar) override {
        if (auto* viewport = registrar.EditorViewport()) viewport->AddToViewport(std::make_shared<UCandidateWidget>());
        throw std::runtime_error("startup fixture");
    }
};
IMPLEMENT_GAME_MODULE(FThrowingStartup)
