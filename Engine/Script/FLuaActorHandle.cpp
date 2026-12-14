#include "FLuaActorHandle.h"
#include "FLuaSol.h"
#include "../World/AActor.h"
#include "../World/UActorComponent.h"
#include "../Mesh/UMeshComponent.h"
#include "../Light/PointLightComponent.h"
#include "../Physics/UShapeComponent.h"
#include "../Core/Reflection/FClassInfo.h"
#include "../Render/RenderingThread.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace {
constexpr const char* ActorMeta = "Engine.ActorHandle";
constexpr const char* TransformMeta = "Engine.TransformHandle";
constexpr const char* ComponentMeta = "Engine.ComponentHandle";
struct Record { AActor* actor; std::uint64_t generation; };
struct TransformHandle { FLuaActorHandle actor; };
struct ComponentHandle { FLuaActorHandle actor; std::uint64_t component; };
std::unordered_map<std::uint64_t, Record>& Actors() { static std::unordered_map<std::uint64_t, Record> map; return map; }
std::unordered_map<AActor*, FLuaActorHandle>& ActorIds() { static std::unordered_map<AActor*, FLuaActorHandle> map; return map; }
std::atomic<std::uint64_t> nextId{1};

AActor* Find(FLuaActorHandle h) noexcept {
    const auto found = Actors().find(h.id);
    return found != Actors().end() && found->second.generation == h.generation ? found->second.actor : nullptr;
}
AActor& Resolve(FLuaActorHandle h) {
    if (!IsInGameThread()) throw std::runtime_error("actor access requires the game thread");
    auto* actor = Find(h); if (!actor) throw std::runtime_error("destroyed actor"); return *actor;
}
template<class T> T& Check(lua_State* state, int index, const char* meta) {
    auto* value = static_cast<T*>(luaL_testudata(state, index, meta));
    if (!value) throw std::runtime_error("invalid handle"); return *value;
}
const char* Key(lua_State* state, int index) {
    if (lua_type(state, index) != LUA_TSTRING) throw std::runtime_error("expected a string");
    return lua_tostring(state, index);
}
template<class T> T ReadValue(lua_State* state, int index) {
    auto value = sol::stack::check_get<T>(state, index);
    if (!value) throw std::runtime_error("incorrect property value type");
    return *value;
}
template<class T> void PushValue(lua_State* state, T value) { sol::stack::push(state, std::move(value)); }
template<class T> void PushHandle(lua_State* state, const T& value, const char* meta) {
    auto* memory = static_cast<T*>(lua_newuserdatauv(state, sizeof(T), 0));
    new (memory) T(value); luaL_getmetatable(state, meta); lua_setmetatable(state, -2);
}
UActorComponent& ResolveComponent(ComponentHandle handle) {
    auto& actor = Resolve(handle.actor);
    for (const auto& component : actor.Components())
        if (component->RuntimeIdentity() == handle.component) return *component;
    throw std::runtime_error("destroyed component");
}
template<int (*Function)(lua_State*)> int Protected(lua_State* state) {
    char detail[1024] = {};
    try { return Function(state); }
    catch (const std::exception& error) { std::snprintf(detail, sizeof(detail), "%s", error.what()); }
    catch (...) { std::snprintf(detail, sizeof(detail), "unknown native error"); }
    return luaL_error(state, "%s", detail);
}
int ActorValid(lua_State* state) {
    const auto h = Check<FLuaActorHandle>(state, 1, ActorMeta);
    if (!IsInGameThread()) throw std::runtime_error("actor access requires the game thread");
    lua_pushboolean(state, Find(h) != nullptr); return 1;
}
int ActorComponent(lua_State* state) {
    auto h = Check<FLuaActorHandle>(state, 1, ActorMeta); auto& actor = Resolve(h);
    const std::string type = Key(state, 2); UActorComponent* component = nullptr;
    if (type == "PointLight") component = actor.FindComponent<PointLightComponent>();
    else if (type == "Mesh") component = actor.FindComponent<UMeshComponent>();
    if (!component) { lua_pushnil(state); return 1; }
    PushHandle(state, ComponentHandle{h, component->RuntimeIdentity()}, ComponentMeta); return 1;
}
int ActorAddForce(lua_State* state) {
    auto& actor = Resolve(Check<FLuaActorHandle>(state, 1, ActorMeta));
    const auto value = ReadValue<glm::vec3>(state, 2);
    if (!actor.physics || actor.physics->IsStatic()) throw std::runtime_error("actor is not simulating physics");
    actor.physics->AddForce(value); return 0;
}
int ActorSetVelocity(lua_State* state) {
    auto& actor = Resolve(Check<FLuaActorHandle>(state, 1, ActorMeta));
    const auto value = ReadValue<glm::vec3>(state, 2);
    if (!actor.physics || actor.physics->IsStatic()) throw std::runtime_error("actor is not simulating physics");
    actor.physics->velocity = value; return 0;
}
struct PropTarget { const FPropInfo* prop; void* object; };
PropTarget Property(AActor& actor, const char* name) {
    for (const auto& resolved : ResolveProps(actor.TypeName(), EClassKind::Actor)) {
        if (std::string_view(resolved.prop->name) != name) continue;
        void* object = resolved.declaring->fromActor ? resolved.declaring->fromActor(&actor) : nullptr;
        if (!object) throw std::runtime_error("reflected property owner mismatch");
        return {resolved.prop, object};
    }
    throw std::runtime_error(std::string("unknown reflected property: ") + name);
}
int ActorGet(lua_State* state) {
    auto& actor = Resolve(Check<FLuaActorHandle>(state, 1, ActorMeta));
    const auto target = Property(actor, Key(state, 2));
    const auto* data = static_cast<const char*>(target.object) + target.prop->offset;
    switch (target.prop->type) {
    case EPropType::Float: lua_pushnumber(state, *reinterpret_cast<const float*>(data)); break;
    case EPropType::Int: lua_pushinteger(state, *reinterpret_cast<const int*>(data)); break;
    case EPropType::Bool: lua_pushboolean(state, *reinterpret_cast<const bool*>(data)); break;
    case EPropType::Vec3: PushValue(state, *reinterpret_cast<const glm::vec3*>(data)); break;
    case EPropType::Color: PushValue(state, *reinterpret_cast<const glm::vec4*>(data)); break;
    case EPropType::String: { const auto& v = *reinterpret_cast<const std::string*>(data); lua_pushlstring(state, v.data(), v.size()); break; }
    }
    return 1;
}
int ActorSet(lua_State* state) {
    auto& actor = Resolve(Check<FLuaActorHandle>(state, 1, ActorMeta));
    const auto target = Property(actor, Key(state, 2));
    switch (target.prop->type) {
    case EPropType::Float: { if (lua_type(state, 3) != LUA_TNUMBER) throw std::runtime_error("expected number"); float v = static_cast<float>(lua_tonumber(state, 3)); WriteProp(*target.prop, target.object, &v); break; }
    case EPropType::Int: { if (!lua_isinteger(state, 3)) throw std::runtime_error("expected integer"); const auto n = lua_tointeger(state, 3); if (n < (std::numeric_limits<int>::min)() || n > (std::numeric_limits<int>::max)()) throw std::runtime_error("integer out of range"); int v = static_cast<int>(n); WriteProp(*target.prop, target.object, &v); break; }
    case EPropType::Bool: { if (lua_type(state, 3) != LUA_TBOOLEAN) throw std::runtime_error("expected boolean"); bool v = lua_toboolean(state, 3) != 0; WriteProp(*target.prop, target.object, &v); break; }
    case EPropType::Vec3: { auto v = ReadValue<glm::vec3>(state, 3); WriteProp(*target.prop, target.object, &v); break; }
    case EPropType::Color: { auto v = ReadValue<glm::vec4>(state, 3); WriteProp(*target.prop, target.object, &v); break; }
    case EPropType::String: { size_t size = 0; if (lua_type(state, 3) != LUA_TSTRING) throw std::runtime_error("expected string"); const char* text = lua_tolstring(state, 3, &size); std::string v(text, size); WriteProp(*target.prop, target.object, &v); break; }
    }
    return 0;
}
int ActorIndex(lua_State* state) {
    const auto h = Check<FLuaActorHandle>(state, 1, ActorMeta); const std::string_view key(Key(state, 2));
    if (key == "IsValid") { lua_pushcfunction(state, Protected<ActorValid>); return 1; }
    auto& actor = Resolve(h);
    if (key == "Name") { lua_pushlstring(state, actor.name.data(), actor.name.size()); return 1; }
    if (key == "Transform") { PushHandle(state, TransformHandle{h}, TransformMeta); return 1; }
    if (key == "GetComponent") { lua_pushcfunction(state, Protected<ActorComponent>); return 1; }
    if (key == "AddForce") { lua_pushcfunction(state, Protected<ActorAddForce>); return 1; }
    if (key == "SetVelocity") { lua_pushcfunction(state, Protected<ActorSetVelocity>); return 1; }
    if (key == "Get") { lua_pushcfunction(state, Protected<ActorGet>); return 1; }
    if (key == "Set") { lua_pushcfunction(state, Protected<ActorSet>); return 1; }
    lua_pushnil(state); return 1;
}
int TransformIndex(lua_State* state) {
    auto& actor = Resolve(Check<TransformHandle>(state, 1, TransformMeta).actor); const std::string_view key(Key(state, 2));
    if (key == "Location") PushValue(state, actor.GetActorLocation());
    else if (key == "Rotation") PushValue(state, actor.GetActorRotation());
    else if (key == "Scale") PushValue(state, actor.GetActorScale());
    else lua_pushnil(state); return 1;
}
int TransformSet(lua_State* state) {
    auto& actor = Resolve(Check<TransformHandle>(state, 1, TransformMeta).actor); const std::string_view key(Key(state, 2));
    const auto value = ReadValue<glm::vec3>(state, 3);
    if (key == "Location") {
        if (const auto* parent = actor.RootComponent->attachParent) {
            const auto& transform = parent->GetWorldMatrix();
            if (std::abs(glm::determinant(glm::mat3(transform))) < 1.e-8f) throw std::runtime_error("parent transform is not invertible");
            actor.SetActorLocation(glm::vec3(glm::inverse(transform) * glm::vec4(value, 1.f)));
        } else actor.SetActorLocation(value);
    }
    else if (key == "Rotation") actor.SetActorRotation(value);
    else if (key == "Scale") actor.SetActorScale(value);
    else throw std::runtime_error("unknown transform field"); return 0;
}
int ComponentIndex(lua_State* state) {
    auto& component = ResolveComponent(Check<ComponentHandle>(state, 1, ComponentMeta)); const std::string_view key(Key(state, 2));
    if (auto* light = dynamic_cast<PointLightComponent*>(&component)) {
        if (key == "Intensity") lua_pushnumber(state, light->LightIntensity.x);
        else if (key == "Color") PushValue(state, glm::vec4(light->LightColor, 1.f));
        else if (key == "AttenuationRadius") lua_pushnumber(state, light->AttenuationRadius);
        else lua_pushnil(state);
    } else if (auto* mesh = dynamic_cast<UMeshComponent*>(&component); mesh && key == "Visible") lua_pushboolean(state, mesh->IsVisible());
    else lua_pushnil(state); return 1;
}
int ComponentSet(lua_State* state) {
    auto& component = ResolveComponent(Check<ComponentHandle>(state, 1, ComponentMeta)); const std::string_view key(Key(state, 2));
    if (auto* light = dynamic_cast<PointLightComponent*>(&component)) {
        if (key == "Color") { auto v = ReadValue<glm::vec4>(state, 3); light->LightColor = glm::vec3(v); }
        else if (key == "Intensity" || key == "AttenuationRadius") {
            if (lua_type(state, 3) != LUA_TNUMBER) throw std::runtime_error("expected number");
            float value = static_cast<float>(lua_tonumber(state, 3));
            if (key == "Intensity") light->LightIntensity = glm::vec3(value); else light->AttenuationRadius = value;
        } else throw std::runtime_error("unknown light field");
        light->MarkRenderDynamicDataDirty(); return 0;
    }
    if (auto* mesh = dynamic_cast<UMeshComponent*>(&component); mesh && key == "Visible") {
        if (lua_type(state, 3) != LUA_TBOOLEAN) throw std::runtime_error("expected boolean"); mesh->SetVisible(lua_toboolean(state, 3) != 0); return 0;
    }
    throw std::runtime_error("unknown component field");
}
void Metatable(lua_State* state, const char* name, lua_CFunction index, lua_CFunction write) {
    luaL_newmetatable(state, name);
    lua_pushcfunction(state, index); lua_setfield(state, -2, "__index");
    if (write) { lua_pushcfunction(state, write); lua_setfield(state, -2, "__newindex"); }
    lua_pushboolean(state, 0); lua_setfield(state, -2, "__metatable");
    lua_pop(state, 1);
}
int InstallMetatables(lua_State* state) {
    Metatable(state, ActorMeta, Protected<ActorIndex>, nullptr);
    Metatable(state, TransformMeta, Protected<TransformIndex>, Protected<TransformSet>);
    Metatable(state, ComponentMeta, Protected<ComponentIndex>, Protected<ComponentSet>);
    return 0;
}
}
void RegisterLuaActor(AActor& actor) {
    if (ActorIds().find(&actor) != ActorIds().end()) throw std::logic_error("actor is already registered for scripting");
    const auto id = nextId.fetch_add(1, std::memory_order_relaxed);
    FLuaActorHandle handle{id, id}; Actors().emplace(id, Record{&actor, id});
    try { ActorIds().emplace(&actor, handle); } catch (...) { Actors().erase(id); throw; }
}
void UnregisterLuaActor(AActor& actor) noexcept {
    const auto found = ActorIds().find(&actor); if (found == ActorIds().end()) return;
    Actors().erase(found->second.id); ActorIds().erase(found);
}
FLuaActorHandle MakeLuaActorHandle(AActor& actor) {
    const auto found = ActorIds().find(&actor); if (found == ActorIds().end()) throw std::runtime_error("destroyed actor"); return found->second;
}
bool HasLuaActorHandle(AActor& actor) noexcept { return ActorIds().find(&actor) != ActorIds().end(); }
void PrepareLuaActorBindings(lua_State* state) {
    if (!state) return;
    const int top = lua_gettop(state);
    if (!lua_checkstack(state, 1)) throw std::runtime_error("cannot reserve Lua actor binding stack");
    lua_pushcfunction(state, InstallMetatables);
    if (lua_pcall(state, 0, 0, 0) != LUA_OK) {
        const char* error = lua_tostring(state, -1);
        const std::string message = error ? error : "cannot install Lua actor bindings";
        lua_settop(state, top); throw std::runtime_error(message);
    }
    lua_settop(state, top);
}
void PushLuaActorHandle(lua_State* state, FLuaActorHandle handle) {
    InstallMetatables(state);
    PushHandle(state, handle, ActorMeta);
}
