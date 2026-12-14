#include "FModuleRegistrar.h"
#include <utility>
FConsoleSinkHandle FModuleRegistrar::AddConsoleSink(std::function<void(const std::string&)> sink) {
    auto handle = FConsoleManager::Get().RegisterConsoleVariableSink([sink = std::move(sink)] { sink({}); });
    sinks_.push_back(handle);
    return handle;
}
void FModuleRegistrar::RegisterClassInfo(FClassInfo*) { /* Reflection registry is added by M3. */ }
void FModuleRegistrar::UnregisterAll() {
    FActorFactory::UnregisterModule(owner_);
    FComponentFactory::UnregisterModule(owner_);
    for (auto handle : sinks_) FConsoleManager::Get().UnregisterSink(handle);
    sinks_.clear();
}
