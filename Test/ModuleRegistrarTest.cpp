#include "FModuleRegistrar.h"
#include "AActor.h"
#include "UActorComponent.h"
#define GAME_BUILD
#include "IGameModule.h"
#include <cassert>

class FTestActor : public AActor {};
class FTestComponent : public UActorComponent {
    std::string_view TypeName() const override { return "TestComponent"; }
};
int main() {
    assert(GetStaticGameModuleOwner() && GetStaticGameModuleOwner() == GetStaticGameModuleOwner());
    int a = 0, b = 0;
    FModuleRegistrar first(&a), second(&b);
    FActorFactory::Register("TestEngineType", []() -> AActor* { return new FTestActor; });
    FActorFactory::UnregisterModule(nullptr);
    assert(FActorFactory::Has("TestEngineType"));
    bool rejected = false;
    try { FModuleRegistrar nullOwner(nullptr); } catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
    assert(FActorFactory::Has("TestEngineType"));
    first.RegisterActor<FTestActor>("TestFoo");
    second.RegisterActor<FTestActor>("TestBar");
    first.RegisterComponent<FTestComponent>("TestComponent");
    int calls = 0;
    first.AddConsoleSink([&](const std::string&) { ++calls; });
    auto* variable = FConsoleManager::Get().RegisterConsoleVariable("test.registry", 0, "");
    variable->Set("1"); FConsoleManager::Get().CallAllConsoleVariableSinks();
    assert(calls == 1 && FActorFactory::Has("TestFoo") && FActorFactory::Has("TestBar"));
    first.UnregisterAll();
    assert(!FActorFactory::Has("TestFoo") && FActorFactory::Has("TestBar") && FActorFactory::Has("TestEngineType"));
    assert(!FComponentFactory::Has("TestComponent"));
    variable->Set("2"); FConsoleManager::Get().CallAllConsoleVariableSinks();
    assert(calls == 1);
    first.RegisterActor<FTestActor>("TestFoo");
    auto* instance = FActorFactory::Create("TestFoo"); assert(instance); delete instance;
    first.UnregisterAll(); second.UnregisterAll();
}
