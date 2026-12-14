#pragma once
#include "EngineAPI.h"
#include "FConsoleManager.h"
#include "../Serialization/FArchive.h"
#include <vector>
class FClassInfo;
class ENGINE_API FModuleRegistrar {
public:
    explicit FModuleRegistrar(FModuleHandle owner) : owner_(owner) {}
    template<class T> void RegisterActor(const char* type) {
        FActorFactory::Register(type, []() -> AActor* { return new T(); }, owner_);
    }
    template<class T> void RegisterComponent(const char* type) {
        FComponentFactory::Register(type, []() -> UActorComponent* { return new T(); }, owner_);
    }
    FConsoleSinkHandle AddConsoleSink(std::function<void(const std::string&)> sink);
    void RegisterClassInfo(FClassInfo* info);
    void UnregisterAll();
private:
    FModuleHandle owner_;
    std::vector<FConsoleSinkHandle> sinks_;
};
