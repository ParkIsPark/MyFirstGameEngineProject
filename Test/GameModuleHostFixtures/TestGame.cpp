#include "../../Engine/Core/IGameModule.h"
#include "../../Engine/Core/FModuleRegistrar.h"
#include "../../Engine/World/AActor.h"
#include "../../Engine/Mesh/UMeshComponent.h"
class ATestSpinner : public AActor {
public:
    UMeshComponent *head, *body;
    ATestSpinner() {
        name = TEST_VARIANT;
#ifdef TEST_LAYOUT_A
        head = CreateDefaultSubobject<UMeshComponent>("Head");
        CreateDefaultSubobject<UMeshComponent>("Removed");
        body = CreateDefaultSubobject<UMeshComponent>("Body");
#else
        body = CreateDefaultSubobject<UMeshComponent>("Body");
        auto* added = CreateDefaultSubobject<UMeshComponent>("Added"); added->MaxDrawDistance = 44.f;
        head = CreateDefaultSubobject<UMeshComponent>("Head");
#endif
        SetMesh(body);
    }
    const char* TypeName() const override { return "TestSpinner"; }
};
class FTestModule : public IGameModule {
public:
    void Startup(FModuleRegistrar& r) override { r.RegisterActor<ATestSpinner>("TestSpinner"); }
};
IMPLEMENT_GAME_MODULE(FTestModule)
