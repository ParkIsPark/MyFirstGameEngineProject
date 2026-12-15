#pragma once
#include "../../Core/EngineAPI.h"
struct lua_State;
class UScriptSubsystem;
ENGINE_API void InstallLuaCoreBindings(lua_State* state, UScriptSubsystem& scripts);
void DisableInspectionCoreFinalizers(lua_State* state, int savedTable);
void RestoreInspectionCoreFinalizers(lua_State* state, int savedTable);
