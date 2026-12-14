#include "FModuleRegistrar.h"
#include "Reflection/FClassInfo.h"
#include <utility>
#include <cstdio>
FConsoleSinkHandle FModuleRegistrar::AddConsoleSink(std::function<void(const std::string&)> sink) {
    auto handle = FConsoleManager::Get().RegisterConsoleVariableSink([sink = std::move(sink)] { sink({}); }, owner_);
    sinks_.push_back(handle);
    return handle;
}
bool FModuleRegistrar::RegisterClassInfo(FClassInfo* info) { return ::RegisterClassInfo(info, owner_); }
void FModuleRegistrar::RegisterLuaBinding(FLuaBindingRegistry& registry, std::string name, FLuaBindingInstaller installer) {
    registry.Register(std::move(name), std::move(installer), owner_);
}
void FModuleRegistrar::RegisterLuaWorldBinding(FLuaBindingRegistry& registry, std::string name, FLuaWorldBindingInstaller installer) {
    registry.RegisterWorldBinding(std::move(name),std::move(installer),owner_);
}
void FModuleRegistrar::RegisterLuaWorldBinding(std::string name, FLuaWorldBindingInstaller installer) {
    RegisterLuaWorldBindingForModule(std::move(name),std::move(installer),owner_);
}
void FModuleRegistrar::UnregisterAll() {
    if (!owner_) { std::fputs("[ModuleRegistrar] Cannot unregister the engine owner.\n", stderr); return; }
    FWorldSubsystemCollection::UnregisterModule(owner_);
    UnregisterClassInfoModule(owner_);
    FActorFactory::UnregisterModule(owner_);
    FComponentFactory::UnregisterModule(owner_);
    FConsoleManager::Get().UnregisterSinksForModule(owner_);
    UnregisterLuaBindingsForModule(owner_);
    for (auto handle : sinks_) FConsoleManager::Get().UnregisterSink(handle);
    sinks_.clear();
}
