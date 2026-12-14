#include "../../Engine/Framework/FGameModuleHost.h"
#include "../../Engine/Serialization/FArchive.h"
#include "../../Engine/World/AActor.h"
#include "../../Engine/World/UWorld.h"
#include "../../Engine/Mesh/UMeshComponent.h"
#include "../../Engine/Serialization/FWorldSerializer.h"
#include <cassert>
#include <filesystem>
#include <memory>
#include <cstdio>
int main(int argc, char** argv) {
    assert(argc == 5);
    namespace fs = std::filesystem;
    FActorFactory::Register("UnownedExternal", []() -> AActor* { return new AActor(); });
    assert(!FActorFactory::Has("UnownedExternal"));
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
        assert(actor); actor->name = "SavedSpinner";
        for (const auto& component : actor->Components()) if (auto* mesh = dynamic_cast<UMeshComponent*>(component.get())) {
            if (mesh->defaultSubobjectName == "Head") mesh->MaxDrawDistance = 11.f;
            if (mesh->defaultSubobjectName == "Body") mesh->MaxDrawDistance = 22.f;
            if (mesh->defaultSubobjectName == "Removed") mesh->MaxDrawDistance = 33.f;
        }
        world.Spawn(actor);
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
        auto* actor = restored->GetScene().Actors[0];
        assert(std::string(actor->TypeName()) == "TestSpinner" && actor->Components().size() == 5);
        bool head=false, body=false, added=false, removed=false;
        for (const auto& component : actor->Components()) {
            if (component->unknownTypePlaceholder && component->defaultSubobjectName == "Removed") removed=true;
            if (auto* mesh = dynamic_cast<UMeshComponent*>(component.get())) {
                if (mesh->defaultSubobjectName == "Head" && mesh->MaxDrawDistance == 11.f) head=true;
                if (mesh->defaultSubobjectName == "Body" && mesh->MaxDrawDistance == 22.f && actor->mesh == mesh) body=true;
                if (mesh->defaultSubobjectName == "Added" && mesh->MaxDrawDistance == 44.f) added=true;
            }
        }
        assert(head && body && added && removed);
        assert(FWorldSerializer::Save(*restored).find("Subobject = Removed") != std::string::npos);
    }
    { std::unique_ptr<AActor> actor(FActorFactory::Create("TestSpinner")); assert(actor && actor->name == "B"); }
    host.Unload();
    assert(!FActorFactory::Has("TestSpinner"));
    std::puts("GameModuleHostTest: PASS");
}
