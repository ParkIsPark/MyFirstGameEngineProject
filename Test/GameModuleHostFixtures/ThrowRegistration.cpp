#include "../../Engine/Core/IGameModule.h"
#include "../../Engine/Core/FModuleRegistrar.h"
class UDuplicateFixture : public UWorldSubsystem {};
class FThrowingRegistration : public IGameModule {
public:
    void Startup(FModuleRegistrar& registrar) override {
        registrar.RegisterWorldSubsystem<UDuplicateFixture>("DuplicateFixture");
        registrar.RegisterWorldSubsystem<UDuplicateFixture>("DuplicateFixture");
    }
};
IMPLEMENT_GAME_MODULE(FThrowingRegistration)
