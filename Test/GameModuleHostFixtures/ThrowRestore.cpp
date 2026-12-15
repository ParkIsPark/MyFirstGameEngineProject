#include "../../Engine/Core/IGameModule.h"
#include "../../Engine/Core/FModuleRegistrar.h"
#include "../../Engine/World/AActor.h"
#include "../../Engine/World/UActorComponent.h"
#include <stdexcept>
#include <cstdio>
#include <memory>
#include "../../Engine/UI/FWidgetApplication.h"
#include "../../Engine/UI/UButton.h"
static bool moduleAlive = false;
class URestoreWidget : public UButton { public: ~URestoreWidget() override { std::puts(moduleAlive ? "[Fixture] restore widget destroyed before shutdown" : "[Fixture] restore widget destroyed after shutdown"); } };
class UThrowRestoreComponent : public UActorComponent {
public:
    std::string_view TypeName() const override { return "ThrowRestoreComponent"; }
    void Serialize(FArchive&) override { std::fputs("[Fixture] DLL component Serialize throwing\n", stderr); throw std::runtime_error("DLL component fixture"); }
};
class AThrowRestoreActor : public AActor {
public:
    AThrowRestoreActor() { CreateDefaultSubobject<UThrowRestoreComponent>("Visual"); }
    const char* TypeName() const override { return "RotatingCube"; }
};
class FThrowRestoreModule : public IGameModule {
public:
    void Startup(FModuleRegistrar& r) override {
        moduleAlive = true;
        if (auto* viewport = r.EditorViewport()) viewport->AddToViewport(std::make_shared<URestoreWidget>());
        r.RegisterActor<AThrowRestoreActor>("RotatingCube");
        r.RegisterComponent<UThrowRestoreComponent>("ThrowRestoreComponent");
    }
    void Shutdown() override { moduleAlive = false; }
};
IMPLEMENT_GAME_MODULE(FThrowRestoreModule)
