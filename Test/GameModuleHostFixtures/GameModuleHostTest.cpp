#include "../../Engine/Framework/FGameModuleHost.h"
#include "../../Engine/Serialization/FArchive.h"
#include "../../Engine/World/AActor.h"
#include <cassert>
#include <filesystem>
#include <memory>
#include <cstdio>
int main(int argc, char** argv) {
    assert(argc == 4);
    namespace fs = std::filesystem;
    FGameModuleHost host;
    assert(!host.Load(argv[3]));
    assert(host.Load(argv[1]));
    assert(FActorFactory::Has("TestSpinner"));
    { std::unique_ptr<AActor> actor(FActorFactory::Create("TestSpinner")); assert(actor && std::string(actor->TypeName()) == "A"); }
    std::error_code ec;
    fs::copy_file(argv[2], argv[1], fs::copy_options::overwrite_existing, ec);
    assert(!ec); // The build output is not the loaded image.
    host.Unload();
    assert(!FActorFactory::Has("TestSpinner"));
    assert(host.Load(argv[1]));
    { std::unique_ptr<AActor> actor(FActorFactory::Create("TestSpinner")); assert(actor && std::string(actor->TypeName()) == "B"); }
    host.Unload();
    assert(!FActorFactory::Has("TestSpinner"));
    std::puts("GameModuleHostTest: PASS");
}
