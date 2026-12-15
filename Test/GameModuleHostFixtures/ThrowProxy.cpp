#include "../../Engine/Core/IGameModule.h"
#include "../../Engine/Core/FModuleRegistrar.h"
#include "../../Engine/World/AActor.h"
#include "../../Engine/Physics/UPrimitiveComponent.h"
#include "../../Engine/UI/FWidgetApplication.h"
#include "../../Engine/UI/UButton.h"
#include <stdexcept>
#include <cstdio>
#include <memory>
static bool moduleAlive=false;
class UProxyWidget : public UButton { public: ~UProxyWidget() override { std::puts(moduleAlive ? "[Fixture] restore widget destroyed before shutdown" : "[Fixture] restore widget destroyed after shutdown"); } };
class UThrowProxyComponent : public UPrimitiveComponent {
public:
    std::string_view TypeName() const override { return "ThrowRestoreComponent"; }
    FPrimitiveSceneProxy* CreateSceneProxy() override { throw std::runtime_error("DLL proxy fixture"); }
};
class AThrowProxyActor : public AActor {
public:
    AThrowProxyActor() { CreateDefaultSubobject<UThrowProxyComponent>("Visual"); }
    const char* TypeName() const override { return "RotatingCube"; }
};
class FThrowProxyModule : public IGameModule {
public:
    void Startup(FModuleRegistrar& r) override {
        moduleAlive=true;
        if(auto* viewport=r.EditorViewport()) viewport->AddToViewport(std::make_shared<UProxyWidget>());
        r.RegisterActor<AThrowProxyActor>("RotatingCube"); r.RegisterComponent<UThrowProxyComponent>("ThrowRestoreComponent");
    }
    void Shutdown() override { moduleAlive=false; }
};
IMPLEMENT_GAME_MODULE(FThrowProxyModule)
