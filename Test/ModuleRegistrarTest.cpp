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
    first.RegisterActor<FTestActor>("TestAlpha");
    second.RegisterActor<FTestActor>("TestBar");
    first.RegisterComponent<FTestComponent>("TestComponent");
    bool actorCollision=false, componentCollision=false, engineCollision=false;
    try { second.RegisterActor<FTestActor>("TestFoo"); } catch(const std::invalid_argument&) { actorCollision=true; }
    try { second.RegisterComponent<FTestComponent>("TestComponent"); } catch(const std::invalid_argument&) { componentCollision=true; }
    try { second.RegisterActor<FTestActor>("TestEngineType"); } catch(const std::invalid_argument&) { engineCollision=true; }
    assert(actorCollision && componentCollision && engineCollision);
    second.UnregisterAll();
    { auto* actor=FActorFactory::Create("TestFoo"); auto* component=FComponentFactory::Create("TestComponent"); assert(actor && component && FActorFactory::Has("TestEngineType")); delete actor; delete component; }
    second.RegisterActor<FTestActor>("TestBar");
    const auto firstActors = FActorFactory::EntriesOwnedBy(&a);
    const auto firstComponents = FComponentFactory::EntriesOwnedBy(&a);
    assert(firstActors.size() == 2 && firstActors[0].typeName == "TestAlpha" && firstActors[1].typeName == "TestFoo");
    assert(firstComponents.size() == 1 && firstComponents[0].typeName == "TestComponent");
    assert(FActorFactory::EntriesOwnedBy(nullptr).empty());
    int calls = 0;
    first.AddConsoleSink([&](const std::string&) { ++calls; });
    FConsoleManager::Get().RegisterConsoleVariableSink([&] { calls += 10; }, &a);
    FLuaBindingRegistry bindings;
    first.RegisterLuaBinding(bindings, "owned", [](lua_State*) {});
    bool nullSink = false, nullBinding = false;
    try { FConsoleManager::Get().RegisterConsoleVariableSink([] {}, nullptr); } catch (const std::invalid_argument&) { nullSink = true; }
    try { bindings.Register("null", [](lua_State*) {}, nullptr); } catch (const std::invalid_argument&) { nullBinding = true; }
    assert(nullSink && nullBinding);
    { FLuaBindingRegistry shortLived; first.RegisterLuaBinding(shortLived, "temporary", [](lua_State*) {}); }
    auto* variable = FConsoleManager::Get().RegisterConsoleVariable("test.registry", 0, "");
    variable->Set("1"); FConsoleManager::Get().CallAllConsoleVariableSinks();
    assert(calls == 11 && FActorFactory::Has("TestFoo") && FActorFactory::Has("TestBar"));
    first.UnregisterAll();
    assert(FActorFactory::EntriesOwnedBy(&a).empty() && FComponentFactory::EntriesOwnedBy(&a).empty());
    assert(FActorFactory::EntriesOwnedBy(&b).size() == 1);
    assert(!FActorFactory::Has("TestFoo") && FActorFactory::Has("TestBar") && FActorFactory::Has("TestEngineType"));
    assert(!FComponentFactory::Has("TestComponent"));
    variable->Set("2"); FConsoleManager::Get().CallAllConsoleVariableSinks();
    assert(calls == 11);
    second.RegisterLuaBinding(bindings, "owned", [](lua_State*) {}); // first owner's entry was removed
    first.RegisterActor<FTestActor>("TestFoo");
    auto* instance = FActorFactory::Create("TestFoo"); assert(instance); delete instance;
    first.UnregisterAll(); second.UnregisterAll();
}
