#pragma once
#include "../Core/EngineAPI.h"
#include <cstdint>
struct lua_State;
class AActor;

struct FLuaActorHandle { std::uint64_t id = 0, generation = 0; };
ENGINE_API void RegisterLuaActor(AActor& actor);
ENGINE_API void UnregisterLuaActor(AActor& actor) noexcept;
ENGINE_API FLuaActorHandle MakeLuaActorHandle(AActor& actor);
ENGINE_API bool HasLuaActorHandle(AActor& actor) noexcept;
ENGINE_API void PrepareLuaActorBindings(lua_State* state);
// Pushes one validated handle userdata; must run inside a protected Lua frame.
ENGINE_API void PushLuaActorHandle(lua_State* state, FLuaActorHandle handle);
