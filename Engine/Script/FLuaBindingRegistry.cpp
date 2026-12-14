#include "FLuaBindingRegistry.h"
#include "LuaInclude.h"

#include <cstdio>
#include <stdexcept>
#include <utility>
#include <algorithm>

namespace
{
    std::vector<FLuaBindingRegistry*>& Registries() { static auto* entries = new std::vector<FLuaBindingRegistry*>; return *entries; }
    struct InstallContext
    {
        const FLuaBindingInstaller& installer;
        char nativeError[1024] = {};
    };

    int InstallProtected(lua_State* state)
    {
        auto* context = static_cast<InstallContext*>(lua_touserdata(state, 1));
        lua_settop(state, 0);
        try
        {
            context->installer(state);
            return 0;
        }
        catch (const std::exception& error)
        {
            std::snprintf(context->nativeError, sizeof(context->nativeError), "%s", error.what());
        }
        catch (...)
        {
            std::snprintf(context->nativeError, sizeof(context->nativeError), "unknown native exception");
        }
        // Conversion cannot allocate/throw inside a catch handler. All C++
        // exception scopes have ended before Lua allocation can longjmp.
        lua_pushstring(state, context->nativeError);
        return lua_error(state);
    }
}

FLuaBindingRegistry::FLuaBindingRegistry() { Registries().push_back(this); }
FLuaBindingRegistry::~FLuaBindingRegistry() {
    auto& registries = Registries();
    registries.erase(std::remove(registries.begin(), registries.end(), this), registries.end());
}
void FLuaBindingRegistry::Register(std::string name, FLuaBindingInstaller installer, FModuleHandle owner)
{
    if (!owner) throw std::invalid_argument("module-owned Lua binding requires an owner");
    RegisterInternal(std::move(name), std::move(installer), owner);
}
void FLuaBindingRegistry::RegisterInternal(std::string name, FLuaBindingInstaller installer, FModuleHandle owner)
{
    if (name.empty() || !installer)
        throw std::invalid_argument("Lua binding requires a name and installer");
    for (const auto& entry : entries_)
        if (entry.name == name)
            throw std::invalid_argument("Duplicate Lua binding: " + name);
    entries_.push_back({std::move(name), std::move(installer), owner});
}
void FLuaBindingRegistry::UnregisterOwner(FModuleHandle owner) {
    if (!owner) return;
    const bool reset = installedOwners_.count(owner) != 0;
    if (reset) { closeState_(); installedOwners_.clear(); }
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [owner](const Entry& entry) { return entry.owner == owner; }), entries_.end());
    if (reset) reopenState_();
}
void FLuaBindingRegistry::SetVmLifecycle(std::function<bool(lua_State*)> ownsState,
    std::function<void()> closeState, std::function<void()> reopenState) {
    if (!installedOwners_.empty()) throw std::logic_error("cannot change Lua VM lifecycle with installed module bindings");
    ownsState_ = std::move(ownsState); closeState_ = std::move(closeState); reopenState_ = std::move(reopenState);
}
void UnregisterLuaBindingsForModule(FModuleHandle owner) {
    if (owner) for (auto* registry : Registries()) registry->UnregisterOwner(owner);
}

void FLuaBindingRegistry::InstallAll(lua_State* state) const
{
    if (!state) throw std::invalid_argument("Lua bindings require a non-null state");
    const int top = lua_gettop(state);
    for (const auto& entry : entries_)
    {
        if (entry.owner) {
            if (!ownsState_ || !closeState_ || !reopenState_ || !ownsState_(state))
                throw std::runtime_error("module Lua binding requires a managed VM lifecycle");
            installedOwners_.insert(entry.owner);
        }
        InstallContext context{entry.installer, {}};
        lua_pushcfunction(state, InstallProtected);
        lua_pushlightuserdata(state, &context);
        if (lua_pcall(state, 1, 0, 0) != LUA_OK)
        {
            const char* detail = lua_tostring(state, -1);
            const std::string message = "Lua binding '" + entry.name + "': " +
                (detail ? detail : "non-string Lua error");
            lua_settop(state, top);
            throw std::runtime_error(message);
        }
        lua_settop(state, top);
    }
}
