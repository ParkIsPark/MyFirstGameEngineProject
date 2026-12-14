#include "SampleRotator.h"
#include "IGameModule.h"
#include "FModuleRegistrar.h"
class FSampleGameModule : public IGameModule {
public:
    void Startup(FModuleRegistrar& registrar) override {
        registrar.RegisterActor<ARotatingCube>("RotatingCube");
        registrar.RegisterClassInfo(ARotatingCube::StaticClassInfo());
    }
};
IMPLEMENT_GAME_MODULE(FSampleGameModule)
