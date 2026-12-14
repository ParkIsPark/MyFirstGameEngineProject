#include "SampleRotator.h"
#include "ScoreSubsystem.h"
#include "IGameModule.h"
#include "FModuleRegistrar.h"
class FSampleGameModule : public IGameModule {
public:
    void Startup(FModuleRegistrar& registrar) override {
        registrar.RegisterActor<ARotatingCube>("RotatingCube");
        registrar.RegisterClassInfo(ARotatingCube::StaticClassInfo());
        registrar.RegisterWorldSubsystem<UScoreSubsystem>("ScoreSubsystem");
        registrar.RegisterClassInfo(UScoreSubsystem::StaticClassInfo());
    }
};
IMPLEMENT_GAME_MODULE(FSampleGameModule)
