#pragma once
#include "EngineAPI.h"
#include "FConsoleManager.h"
#include "../Serialization/FArchive.h"
#include "Reflection/ReflectMacros.h"
#include <cstring>
#include <vector>
#include <stdexcept>
#include "../Script/FLuaBindingRegistry.h"
#include "../Framework/FWorldSubsystemCollection.h"
class FClassInfo;
class FWidgetApplication;
class ENGINE_API FModuleRegistrar {
public:
    explicit FModuleRegistrar(FModuleHandle owner, FWidgetApplication* editorViewport = nullptr) : owner_(owner), editorViewport_(editorViewport) {
        if (!owner) throw std::invalid_argument("module registrar owner must not be null");
    }
    template<class T> void RegisterActor(const char* type) {
        VerifyTypeName<T>(type);
        FActorFactory::Register(type, []() -> AActor* { return new T(); }, owner_);
    }
    template<class T> void RegisterComponent(const char* type) {
        VerifyTypeName<T>(type);
        FComponentFactory::Register(type, []() -> UActorComponent* { return new T(); }, owner_);
    }
    template<class T> void RegisterWorldSubsystem(const char* type) {
        static_assert(std::is_base_of_v<UWorldSubsystem,T>, "T must be a world subsystem");
        VerifyTypeName<T>(type);
        FWorldSubsystemCollection::Register(type, owner_, []() -> UWorldSubsystem* { return new T(); });
    }
    FConsoleSinkHandle AddConsoleSink(std::function<void(const std::string&)> sink);
    void RegisterLuaBinding(FLuaBindingRegistry& registry, std::string name, FLuaBindingInstaller installer);
    void RegisterLuaWorldBinding(FLuaBindingRegistry& registry, std::string name, FLuaWorldBindingInstaller installer);
    void RegisterLuaWorldBinding(std::string name, FLuaWorldBindingInstaller installer);
    bool RegisterClassInfo(FClassInfo* info);
    // Available during editor reload Startup; null during ordinary initial load
    // and in standalone Game. A module can recreate editor-owned HUD roots.
    FWidgetApplication* EditorViewport() const { return editorViewport_; }
    void UnregisterAll();
private:
    template<class T> static void VerifyTypeName(const char* type) {
        if constexpr (THasStaticClassInfo<T>::value) {
            const auto* info=T::StaticClassInfo();
            if (info && info->cppType && *info->cppType==typeid(T) && (!type || std::strcmp(info->name,type)!=0))
                throw std::invalid_argument("factory type does not match reflected TypeName");
        }
    }
    FModuleHandle owner_;
    FWidgetApplication* editorViewport_ = nullptr;
    std::vector<FConsoleSinkHandle> sinks_;
};
