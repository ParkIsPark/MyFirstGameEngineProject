#include "../../Engine/Framework/FGameModuleHost.h"
#include "../../Engine/Serialization/FArchive.h"
#include "../../Engine/World/AActor.h"
#include "../../Engine/World/UWorld.h"
#include "../../Engine/Serialization/FWorldSerializer.h"
#include <cassert>
#include <filesystem>
#include <memory>
#include <cstdio>
int main(int argc, char** argv) {
    assert(argc == 5);
    namespace fs = std::filesystem;
    FGameModuleHost host;
    assert(!host.Load(argv[3]));
    assert(!host.Load(argv[4]));
    assert(host.Load(argv[1]));
    assert(FActorFactory::Has("TestSpinner"));
    { std::unique_ptr<AActor> actor(FActorFactory::Create("TestSpinner")); assert(actor && actor->name == "A"); }
    std::string snapshot;
    {
        UWorld world;
        auto* actor = FActorFactory::Create("TestSpinner");
        assert(actor); actor->name = "SavedSpinner"; world.Spawn(actor);
        snapshot = FWorldSerializer::Save(world);
    }
    std::error_code ec;
    fs::copy_file(argv[2], argv[1], fs::copy_options::overwrite_existing, ec);
    assert(!ec); // The build output is not the loaded image.
    host.Unload();
    assert(!FActorFactory::Has("TestSpinner"));
    {
        std::unique_ptr<UWorld> placeholder(FWorldSerializer::Load(snapshot));
        assert(placeholder && placeholder->GetScene().Actors.size() == 1);
        assert(placeholder->GetScene().Actors[0]->unknownTypeName == "TestSpinner");
        assert(FWorldSerializer::Save(*placeholder).find("Type = TestSpinner") != std::string::npos);
    }
    assert(host.Load(argv[1]));
    {
        std::unique_ptr<UWorld> restored(FWorldSerializer::Load(snapshot));
        assert(restored && restored->GetScene().Actors.size() == 1);
        assert(restored->GetScene().Actors[0]->name == "SavedSpinner");
        assert(std::string(restored->GetScene().Actors[0]->TypeName()) == "TestSpinner");
    }
    { std::unique_ptr<AActor> actor(FActorFactory::Create("TestSpinner")); assert(actor && actor->name == "B"); }
    host.Unload();
    assert(!FActorFactory::Has("TestSpinner"));
    std::puts("GameModuleHostTest: PASS");
}
