#include "LuaCoreBindings.h"
#include "../FLuaSol.h"
#include "../UScriptSubsystem.h"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>
#include <sstream>
#include <type_traits>

// Official sol2 3.3.0 single-header release identifies itself as 3.2.3.
static_assert(SOL_VERSION == 300203, "Re-check sol2 storage finalizer for this version");
static_assert(std::is_trivially_destructible_v<glm::vec3> && std::is_trivially_destructible_v<glm::quat> && std::is_trivially_destructible_v<glm::vec4>,
    "Inspection suppresses finalizers only for trivially destructible core values");

namespace {
struct FTimeView { std::weak_ptr<FLuaCoreState> state; };
int typeNamesKey;
std::shared_ptr<FLuaCoreState> RequireCore(const std::weak_ptr<FLuaCoreState>& weak) {
    auto state = weak.lock();
    if (!state) throw std::runtime_error("script service is unavailable");
    if (state->isGameThread && !state->isGameThread()) throw std::runtime_error("script services require the game thread");
    return state;
}
template<class T> void PinTypeNames(lua_State* state, int& index) {
    // sol2's storage finalizer clears all five registry keys, including keys
    // that were never otherwise interned. Keep them alive so closing the VM
    // cannot allocate while constructing those keys.
    const std::string* names[] = {
        &sol::usertype_traits<T>::metatable(), &sol::usertype_traits<const T>::metatable(),
        &sol::usertype_traits<const T*>::metatable(), &sol::usertype_traits<T*>::metatable(),
        &sol::usertype_traits<sol::d::u<T>>::metatable()
    };
    for (const auto* name : names) {
        lua_pushlstring(state, name->data(), name->size());
        lua_rawseti(state, -2, ++index);
    }
}
template<class T, int First> int DestroyTypeStorage(lua_State* state) noexcept {
    lua_rawgetp(state, LUA_REGISTRYINDEX, &typeNamesKey);
    for (int index = First; index != First + 5; ++index) {
        lua_rawgeti(state, -1, index);
        lua_pushnil(state);
        lua_rawset(state, LUA_REGISTRYINDEX);
    }
    lua_pop(state, 1);
    return sol::detail::user_alloc_destroy<sol::u_detail::usertype_storage<T>>(state);
}
template<class T, int First> void InstallStorageFinalizer(lua_State* state) {
    lua_getglobal(state, sol::usertype_traits<T>::gc_table().c_str());
    if (!lua_getmetatable(state, -1)) throw std::runtime_error("sol2 storage metatable missing");
    lua_pushcfunction(state, (DestroyTypeStorage<T, First>));
    lua_setfield(state, -2, "__gc");
    lua_pushboolean(state, 0); lua_setfield(state, -2, "__metatable");
    lua_pop(state, 2);
}
int SafeUsertypeIndex(lua_State* state) {
    const char* key=lua_type(state,2)==LUA_TSTRING?lua_tostring(state,2):nullptr;
    if(key && key[0]=='_' && key[1]=='_') { lua_pushnil(state); return 1; }
    lua_pushvalue(state,lua_upvalueindex(1)); if(lua_istable(state,-1)) { lua_pushvalue(state,2); lua_gettable(state,-2); return 1; } lua_pushvalue(state,1); lua_pushvalue(state,2); lua_call(state,2,1); return 1;
}
int SafeUsertypeNewIndex(lua_State* state) {
    const char* key=lua_type(state,2)==LUA_TSTRING?lua_tostring(state,2):nullptr;
    if(key && key[0]=='_' && key[1]=='_') return luaL_error(state,"reserved userdata key");
    lua_pushvalue(state,lua_upvalueindex(1)); lua_pushvalue(state,1); lua_pushvalue(state,2); lua_pushvalue(state,3); lua_call(state,3,0); return 0;
}
int ReadOnlyConstructor(lua_State* state) { return luaL_error(state,"constructor is read-only"); }
int CallConstructor(lua_State* state) {
    const int n=lua_gettop(state); lua_pushvalue(state,lua_upvalueindex(1)); lua_insert(state,1); lua_remove(state,2); lua_call(state,n-1,1); return 1;
}
void SealConstructor(lua_State* state,const char* name) {
    lua_getglobal(state,name); lua_newtable(state); lua_newtable(state);
    lua_pushvalue(state,-3); lua_pushcclosure(state,CallConstructor,1); lua_setfield(state,-2,"__call");
    lua_pushcfunction(state,ReadOnlyConstructor); lua_setfield(state,-2,"__newindex");
    lua_pushboolean(state,0); lua_setfield(state,-2,"__metatable"); lua_pushboolean(state,1); lua_setfield(state,-2,"__rawset_locked");
    lua_setmetatable(state,-2); lua_setglobal(state,name); lua_pop(state,1);
}
template<class T> void ProtectMetatable(lua_State* state, const T& value) {
    sol::stack::push(state, value);
    if (lua_getmetatable(state, -1)) {
        lua_getfield(state,-1,"__index");
        if(lua_isfunction(state,-1) || lua_istable(state,-1)) { lua_pushcclosure(state,SafeUsertypeIndex,1); lua_setfield(state,-2,"__index"); } else lua_pop(state,1);
        lua_getfield(state,-1,"__newindex");
        if(lua_isfunction(state,-1)) { lua_pushcclosure(state,SafeUsertypeNewIndex,1); lua_setfield(state,-2,"__newindex"); } else lua_pop(state,1);
        lua_pushboolean(state, 0);
        lua_setfield(state, -2, "__metatable");
        lua_pop(state, 1);
    }
    lua_pop(state, 1);
}
}

namespace {
template<class T> void DisableInspectionFinalizer(lua_State* state,int saved,const T& value,int index) {
    sol::stack::push(state,value); if(!lua_getmetatable(state,-1)) return;
    lua_pushvalue(state,-1); lua_rawseti(state,saved,index*2-1);
    lua_getfield(state,-1,"__gc"); lua_rawseti(state,saved,index*2);
    lua_pushnil(state); lua_setfield(state,-2,"__gc"); lua_pop(state,2);
}
}
void DisableInspectionCoreFinalizers(lua_State* state,int savedTable) {
    const int saved=lua_absindex(state,savedTable);
    DisableInspectionFinalizer(state,saved,glm::vec3(0.f),1);
    DisableInspectionFinalizer(state,saved,glm::quat(1.f,0.f,0.f,0.f),2);
    DisableInspectionFinalizer(state,saved,glm::vec4(0.f),3);
}
void RestoreInspectionCoreFinalizers(lua_State* state,int savedTable) {
    const int saved=lua_absindex(state,savedTable);
    for(int i=1;i<=3;++i) {
        lua_rawgeti(state,saved,i*2-1); lua_rawgeti(state,saved,i*2);
        if(lua_istable(state,-2) && !lua_isnil(state,-1)) lua_setfield(state,-2,"__gc"); else lua_pop(state,1);
        lua_pop(state,1);
    }
}

void InstallLuaCoreBindings(lua_State* state, UScriptSubsystem& scripts)
{
    sol::state_view lua(state);
    lua.new_usertype<glm::vec3>("__Vec3", sol::no_constructor,
        "x", &glm::vec3::x, "y", &glm::vec3::y, "z", &glm::vec3::z,
        "Dot", [](const glm::vec3& a, const glm::vec3& b) { return glm::dot(a, b); },
        "Cross", [](const glm::vec3& a, const glm::vec3& b) { return glm::cross(a, b); },
        "Length", [](const glm::vec3& a) { return glm::length(a); },
        "Normalize", [](const glm::vec3& a) { return glm::length(a) == 0.f ? glm::vec3(0.f) : glm::normalize(a); },
        sol::meta_function::addition, [](const glm::vec3& a, const glm::vec3& b) { return a + b; },
        sol::meta_function::subtraction, [](const glm::vec3& a, const glm::vec3& b) { return a - b; },
        sol::meta_function::multiplication, sol::overload(
            [](const glm::vec3& a, float b) { return a * b; },
            [](float a, const glm::vec3& b) { return a * b; }),
        sol::meta_function::division, [](const glm::vec3& a, float b) { if (b == 0.f) throw std::runtime_error("division by zero"); return a / b; },
        sol::meta_function::equal_to, [](const glm::vec3& a, const glm::vec3& b) { return a == b; },
        sol::meta_function::to_string, [](const glm::vec3& v) { std::ostringstream out; out << "Vec3(" << v.x << ", " << v.y << ", " << v.z << ")"; return out.str(); });
    lua.set_function("Vec3", [](float x, float y, float z) { return glm::vec3(x, y, z); });
    lua["__Vec3"] = sol::nil;

    lua.new_usertype<glm::quat>("__Quat", sol::no_constructor,
        "Rotate", [](const glm::quat& q, const glm::vec3& v) { return q * v; },
        sol::meta_function::multiplication, [](const glm::quat& a, const glm::quat& b) { return a * b; });
    auto quat = lua.create_named_table("Quat");
    quat.set_function("FromEuler", [](const glm::vec3& degrees) { return glm::quat(glm::radians(degrees)); });
    lua["__Quat"] = sol::nil;

    lua.new_usertype<glm::vec4>("__Color", sol::no_constructor,
        "r", &glm::vec4::r, "g", &glm::vec4::g, "b", &glm::vec4::b, "a", &glm::vec4::a);
    lua.set_function("Color", [](float r, float g, float b, float a) { return glm::vec4(r, g, b, a); });
    lua["__Color"] = sol::nil;

    lua.new_usertype<FTimeView>("__Time", sol::no_constructor,
        "Delta", sol::property([](const FTimeView& t) { return RequireCore(t.state)->delta; }),
        "Now", sol::property([](const FTimeView& t) { return RequireCore(t.state)->now; }));
    const auto core = scripts.CoreState();
    lua["Time"] = FTimeView{core};
    lua["__Time"] = sol::nil;
    SealConstructor(state,"Vec3"); SealConstructor(state,"Color");
    ProtectMetatable(state, glm::vec3(0.f));
    ProtectMetatable(state, glm::quat(1.f, 0.f, 0.f, 0.f));
    ProtectMetatable(state, glm::vec4(0.f));
    ProtectMetatable(state, FTimeView{core});
    lua_createtable(state, 20, 0);
    int nameIndex = 0;
    PinTypeNames<glm::vec3>(state, nameIndex);
    PinTypeNames<glm::quat>(state, nameIndex);
    PinTypeNames<glm::vec4>(state, nameIndex);
    PinTypeNames<FTimeView>(state, nameIndex);
    lua_rawsetp(state, LUA_REGISTRYINDEX, &typeNamesKey);
    InstallStorageFinalizer<glm::vec3, 1>(state);
    InstallStorageFinalizer<glm::quat, 6>(state);
    InstallStorageFinalizer<glm::vec4, 11>(state);
    InstallStorageFinalizer<FTimeView, 16>(state);
    auto log = lua.create_named_table("Log");
    log.set_function("Info", [core](const std::string& message) { RequireCore(core)->log("Info: " + message); });
    log.set_function("Warn", [core](const std::string& message) { RequireCore(core)->log("Warn: " + message); });
    log.set_function("Error", [core](const std::string& message) { RequireCore(core)->log("Error: " + message); });
}
