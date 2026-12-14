#include "../../Engine/Core/IGameModule.h"
#include "../../Engine/Core/FModuleRegistrar.h"
#include "../../Engine/World/AActor.h"
#include "../../Engine/World/UActorComponent.h"
#include <stdexcept>
#include <cstdio>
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
        r.RegisterActor<AThrowRestoreActor>("RotatingCube");
        r.RegisterComponent<UThrowRestoreComponent>("ThrowRestoreComponent");
    }
};
IMPLEMENT_GAME_MODULE(FThrowRestoreModule)
