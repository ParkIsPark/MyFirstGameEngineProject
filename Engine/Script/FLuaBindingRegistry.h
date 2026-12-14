#pragma once
#include "../Core/EngineAPI.h"

#include <functional>
#include <cstdint>
#include <string>
#include <vector>
#include <utility>
#include <unordered_set>

struct lua_State;
using FLuaBindingInstaller = std::function<void(lua_State*)>;
using FLuaWorldBindingInstaller = std::function<void(lua_State*, int, std::uint64_t)>;
ENGINE_API void RegisterLuaWorldBindingForModule(std::string name, FLuaWorldBindingInstaller installer, FModuleHandle owner);

// Native modules register before subsystem Init. Each installer receives the
// same VM in registration order; its temporary Lua stack values are discarded.
class ENGINE_API FLuaBindingRegistry
{
public:
    FLuaBindingRegistry();
    ~FLuaBindingRegistry();
    FLuaBindingRegistry(const FLuaBindingRegistry&) = delete;
    FLuaBindingRegistry& operator=(const FLuaBindingRegistry&) = delete;
    void Register(std::string name, FLuaBindingInstaller installer, FModuleHandle owner);
    void RegisterWorldBinding(std::string name, FLuaWorldBindingInstaller installer, FModuleHandle owner);
#ifndef ENGINE_DLL_IMPORT
    void EnsureEngineWorldBinding(std::string name, FLuaWorldBindingInstaller installer);
    void RollbackWorldBinding(const std::string& name, FModuleHandle owner) noexcept;
#endif
    bool HasWorldBinding(const std::string& name) const noexcept;
    void InstallWorld(lua_State* state, int environment, std::uint64_t token) const;
#ifndef ENGINE_DLL_IMPORT
    void Register(std::string name, FLuaBindingInstaller installer) { RegisterInternal(std::move(name), std::move(installer), nullptr); }
#endif
    void UnregisterOwner(FModuleHandle owner);
    // The owner supplies VM lifecycle operations before installing module code.
    void SetVmLifecycle(std::function<bool(lua_State*)> ownsState,
                        std::function<void()> closeState, std::function<void()> reopenState);
    void NotifyVmClosed() { installedOwners_.clear(); }
    // Throws a contextual runtime_error on Lua/native installer failure.
    // Earlier installers may have changed the VM; startup discards it on failure.
    void InstallAll(lua_State* state) const;

private:
    void RegisterInternal(std::string name, FLuaBindingInstaller installer, FModuleHandle owner);
    struct Entry
    {
        std::string name;
        FLuaBindingInstaller installer;
        FModuleHandle owner;
    };
    std::vector<Entry> entries_;
    struct WorldEntry { std::string name; FLuaWorldBindingInstaller installer; FModuleHandle owner; };
    std::vector<WorldEntry> worldEntries_;
    mutable std::unordered_set<FModuleHandle> installedOwners_;
    std::function<bool(lua_State*)> ownsState_;
    std::function<void()> closeState_, reopenState_;
};
ENGINE_API void UnregisterLuaBindingsForModule(FModuleHandle owner);
