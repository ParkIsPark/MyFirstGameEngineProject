#pragma once
#include "../Core/EngineAPI.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
struct lua_State;
class AActor;
class UWorld;

struct FLuaActorHandle { std::uint64_t id = 0, generation = 0; };
ENGINE_API void RegisterLuaActor(AActor& actor);
ENGINE_API void UnregisterLuaActor(AActor& actor) noexcept;
ENGINE_API FLuaActorHandle MakeLuaActorHandle(AActor& actor);
ENGINE_API bool HasLuaActorHandle(AActor& actor) noexcept;
ENGINE_API void PrepareLuaActorBindings(lua_State* state);
// Pushes one validated handle userdata; must run inside a protected Lua frame.
ENGINE_API void PushLuaActorHandle(lua_State* state, FLuaActorHandle handle);
ENGINE_API void RegisterLuaWorld(UWorld& world);
ENGINE_API void UnregisterLuaWorld(UWorld& world) noexcept;
ENGINE_API void PushLuaWorldBindings(lua_State* state, std::uint64_t worldId);
ENGINE_API AActor* FindLuaActor(FLuaActorHandle handle) noexcept;
ENGINE_API UWorld* FindLuaWorld(std::uint64_t worldId) noexcept;
ENGINE_API std::uint64_t LuaWorldToken(std::uint64_t worldId);
ENGINE_API UWorld* ResolveLuaWorldToken(std::uint64_t token) noexcept;
ENGINE_API FLuaActorHandle ReserveLuaActor(AActor& actor);
ENGINE_API void SetLuaReservedWorld(FLuaActorHandle handle, UWorld& world);
ENGINE_API void PrepareLuaUIBindings(lua_State*);
ENGINE_API void PushLuaUIBindings(lua_State*, lua_State*, std::uint64_t, std::uint64_t, const std::filesystem::path&, const std::string&, const std::function<void(std::string_view)>&);
ENGINE_API void RemoveLuaUIBindings(std::uint64_t) noexcept;
ENGINE_API void PushLuaGameBindings(lua_State*, std::uint64_t, std::uint64_t, const std::filesystem::path&);
ENGINE_API void RemoveLuaGameBindings(std::uint64_t) noexcept;
