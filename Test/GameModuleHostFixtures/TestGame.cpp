#include "../../Engine/Core/IGameModule.h"
#include "../../Engine/Core/FModuleRegistrar.h"
#include "../../Engine/World/AActor.h"
#include "../../Engine/Core/Reflection/ReflectMacros.h"
#include <cstdio>
#include "../../Engine/Mesh/UMeshComponent.h"
#include "../../Engine/Script/LuaInclude.h"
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
class UFixtureSubsystem : public UTickableWorldSubsystem {
public:
    bool ShouldCreateSubsystem(EWorldKind) const override { return true; }
    void Initialize(UWorld&) override { std::FILE* f=std::fopen("subsystem-events.log", "a"); if(f) { std::fprintf(f, "init " TEST_VARIANT " %.1f\n", Rate); std::fclose(f); } }
    void Deinitialize() override { std::FILE* f=std::fopen("subsystem-events.log", "a"); if(f) { std::fprintf(f, "end " TEST_VARIANT "\n"); std::fclose(f); } }
    void Tick(float) override {}
    static FClassInfo* StaticClassInfo();
    float Rate=1.f;
    std::string Label="default";
};
REFLECT_BEGIN(UFixtureSubsystem, UTickableWorldSubsystem, "FixtureSubsystem")
    PROP(Rate, PF_Editable | PF_Saved)
    PROP(Label, PF_Editable | PF_Saved)
REFLECT_END()
class FTestModule : public IGameModule {
public:
    void Startup(FModuleRegistrar& r) override {
        r.RegisterActor<ATestSpinner>("TestSpinner"); r.RegisterWorldSubsystem<UFixtureSubsystem>("FixtureSubsystem"); r.RegisterClassInfo(UFixtureSubsystem::StaticClassInfo());
        r.RegisterLuaWorldBinding("Fixture.World",[](lua_State* state,int env,std::uint64_t token) {
            lua_getfield(state,env,"Key"); if(lua_isnil(state,-1)) luaL_error(state,"engine world bindings missing"); lua_pop(state,1);
            lua_pushinteger(state,static_cast<lua_Integer>(token)); lua_setfield(state,env,"FixtureWorldToken");
            lua_pushcfunction(state,[](lua_State* s)->int { lua_pushstring(s,TEST_VARIANT); return 1; }); lua_setfield(state,env,"FixtureVersion");
        });
    }
};
IMPLEMENT_GAME_MODULE(FTestModule)
