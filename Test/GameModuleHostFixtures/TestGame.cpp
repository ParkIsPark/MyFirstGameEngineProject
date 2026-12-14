#include "../../Engine/Core/IGameModule.h"
#include "../../Engine/Core/FModuleRegistrar.h"
#include "../../Engine/World/AActor.h"
class ATestSpinner : public AActor {
public:
    ATestSpinner() { name = TEST_VARIANT; }
    const char* TypeName() const override { return "TestSpinner"; }
};
class FTestModule : public IGameModule {
public:
    void Startup(FModuleRegistrar& r) override { r.RegisterActor<ATestSpinner>("TestSpinner"); }
};
IMPLEMENT_GAME_MODULE(FTestModule)
