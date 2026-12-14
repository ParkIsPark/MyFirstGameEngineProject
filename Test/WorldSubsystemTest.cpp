#include "../Engine/Framework/FWorldSubsystemCollection.h"
#include "../Engine/World/UWorld.h"
#include "../Engine/Core/FModuleRegistrar.h"
#include <cassert>
#include <stdexcept>
#include <string>
#include <vector>

static std::vector<std::string> events;
struct First : UTickableWorldSubsystem {
    void Initialize(UWorld&) override { events.push_back("first init"); }
    void Deinitialize() override { events.push_back("first end"); }
    void OnWorldBeginPlay() override { events.push_back("first begin"); }
    void Tick(float) override { events.push_back("first tick"); }
};
struct Second : UWorldSubsystem {
    void Initialize(UWorld&) override { events.push_back("second init"); }
    void Deinitialize() override { events.push_back("second end"); }
};
struct BadInit : UWorldSubsystem {
    void Initialize(UWorld&) override { events.push_back("bad init"); throw std::runtime_error("expected"); }
    void Deinitialize() override { events.push_back("bad end"); }
};
struct BadTick : UTickableWorldSubsystem {
    ETickableTickType GetTickableTickType() const override { return ETickableTickType::Always; }
    void Tick(float) override { events.push_back("bad tick"); throw std::runtime_error("expected"); }
    void Deinitialize() override { events.push_back("bad tick end"); }
};
struct EditorOnly : UWorldSubsystem {
    bool ShouldCreateSubsystem(EWorldKind kind) const override { return kind==EWorldKind::Editor; }
};
struct PieOnly : UWorldSubsystem {
    bool ShouldCreateSubsystem(EWorldKind kind) const override { return kind==EWorldKind::PIE; }
};
int main() {
    int owner;
    FModuleRegistrar registrar(&owner);
    registrar.RegisterWorldSubsystem<First>("First");
    registrar.RegisterWorldSubsystem<Second>("Second");
    registrar.RegisterWorldSubsystem<BadInit>("BadInit");
    registrar.RegisterWorldSubsystem<BadTick>("BadTick");
    registrar.RegisterWorldSubsystem<EditorOnly>("EditorOnly");
    {
        UWorld world;
        world.InitializeSubsystems(EWorldKind::Editor);
        assert(!world.GetSubsystem<First>() && world.GetSubsystem<EditorOnly>());
    }
    events.clear();
    {
        UWorld world;
        world.InitializeSubsystems(EWorldKind::PIE);
        assert(world.GetSubsystem<First>() && world.GetSubsystem<Second>());
        assert(!world.GetSubsystem<BadInit>() && !world.GetSubsystem<EditorOnly>());
        world.BeginPlay();
        assert((events==std::vector<std::string>{"first init","second init","bad init","first begin"}));
        FTickableGameObject::TickObjects(&world, LEVELTICK_All, false, .1f);
        assert((events==std::vector<std::string>{"first init","second init","bad init","first begin"}));
        FWorldSubsystemCollection collection(world);
        collection.Initialize(EWorldKind::Game);
        events.clear();
        collection.Tick(.1f); collection.Tick(.1f);
        assert((events==std::vector<std::string>{"first tick","bad tick","first tick"}));
        events.clear();
        registrar.UnregisterAll();
        assert(!world.GetSubsystem<First>());
        assert((events==std::vector<std::string>{"bad tick end","second end","first end","bad tick end","second end","first end"}));
    }
    for (const auto& type : FWorldSubsystemCollection::Types()) assert(type.owner != &owner);
    events.clear();
    registrar.RegisterWorldSubsystem<First>("First");
    registrar.RegisterWorldSubsystem<PieOnly>("PieOnly");
    {
        UWorld world;
        world.BeginPlay();
        assert(world.GetSubsystem<First>());
        assert(!world.GetSubsystem<PieOnly>());
        world.EndPlay();
        assert((events==std::vector<std::string>{"first init","first begin","first end"}));
    }
    {
        UWorld world;
        world.InitializeSubsystems(EWorldKind::PIE);
        world.BeginPlay();
        assert(world.GetSubsystem<PieOnly>());
        world.EndPlay();
        world.BeginPlay();
        assert(world.GetSubsystem<PieOnly>());
        world.EndPlay();
    }
    registrar.UnregisterAll();
    return 0;
}
