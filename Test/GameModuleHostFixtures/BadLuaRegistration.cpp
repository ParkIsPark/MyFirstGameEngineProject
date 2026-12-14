#include "FLuaBindingRegistry.h"
void BadLuaRegistration(FLuaBindingRegistry& bindings) { bindings.Register("bad", [](lua_State*) {}); }
