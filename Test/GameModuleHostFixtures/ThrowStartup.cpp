#include "../../Engine/Core/IGameModule.h"
#include <stdexcept>
class FThrowingStartup : public IGameModule {
public:
    void Startup(FModuleRegistrar&) override { throw std::runtime_error("startup fixture"); }
};
IMPLEMENT_GAME_MODULE(FThrowingStartup)
