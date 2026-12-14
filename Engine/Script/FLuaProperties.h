#pragma once
#include "../Core/EngineAPI.h"
#include <glm/glm.hpp>
#include <map>
#include <string>
#include <variant>

struct lua_State;
using FLuaPropertyValue = std::variant<double, bool, std::string, glm::vec3, glm::vec4>;
using FLuaProperties = std::map<std::string, FLuaPropertyValue>;

// These run inside a Lua protected frame. Only scalar, Vec3 and Color values
// are accepted, and values are copied rather than retaining Lua references.
ENGINE_API void ReadLuaProperties(lua_State* state, int module, FLuaProperties& out);
ENGINE_API void ApplyLuaProperties(lua_State* state, int self, const FLuaProperties& defaults, const FLuaProperties& overrides);
ENGINE_API std::string EncodeLuaProperties(const FLuaProperties& values);
ENGINE_API FLuaProperties DecodeLuaProperties(const std::string& text);
