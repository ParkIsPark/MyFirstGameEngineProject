#include "FLuaActorHandle.h"
#include "FLuaSol.h"
#include "../World/AActor.h"
#include "../World/UWorld.h"
#include "../Serialization/FArchive.h"
#include "../Framework/UAudioSubsystem.h"
#include <GLFW/glfw3.h>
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
constexpr const char* AudioMeta = "Engine.AudioHandle";
struct Record { AActor* actor; std::uint64_t generation; bool active; UWorld* pendingWorld=nullptr; };
struct TransformHandle { FLuaActorHandle actor; };
struct ComponentHandle { FLuaActorHandle actor; std::uint64_t component; };
struct AudioHandle { std::uint64_t world, voice; };
std::unordered_map<std::uint64_t, Record>& Actors() { static std::unordered_map<std::uint64_t, Record> map; return map; }
std::unordered_map<AActor*, FLuaActorHandle>& ActorIds() { static std::unordered_map<AActor*, FLuaActorHandle> map; return map; }
struct WorldRecord { UWorld* world; std::uint64_t token; };
std::unordered_map<std::uint64_t, WorldRecord>& Worlds() { static std::unordered_map<std::uint64_t, WorldRecord> map; return map; }
std::unordered_map<std::uint64_t, UWorld*>& WorldTokens() { static std::unordered_map<std::uint64_t, UWorld*> map; return map; }
std::atomic<std::uint64_t> nextWorldToken{1};
std::atomic<std::uint64_t> nextId{1};

AActor* Find(FLuaActorHandle h) noexcept {
    const auto found = Actors().find(h.id);
    return found != Actors().end() && found->second.generation == h.generation && found->second.active ? found->second.actor : nullptr;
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
int ActorDestroy(lua_State* state) {
    auto handle = Check<FLuaActorHandle>(state, 1, ActorMeta);
    if (!IsInGameThread()) throw std::runtime_error("actor access requires the game thread");
    const auto found=Actors().find(handle.id);
    if(found==Actors().end() || found->second.generation!=handle.generation) throw std::runtime_error("destroyed actor");
    auto* world=found->second.active ? found->second.actor->GetWorld() : found->second.pendingWorld;
    if(!world) throw std::runtime_error("destroyed actor"); world->QueueLuaDestroy(handle); return 0;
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
    if (!(target.prop->flags & PF_Script)) throw std::runtime_error("property is not script-writable");
    switch (target.prop->type) {
    case EPropType::Float: { if (lua_type(state, 3) != LUA_TNUMBER) throw std::runtime_error("expected number"); float v = static_cast<float>(lua_tonumber(state, 3)); WriteProp(*target.prop, target.object, &v); break; }
    case EPropType::Int: { int exact = 0; const auto n = lua_tointegerx(state, 3, &exact); if (lua_type(state, 3) != LUA_TNUMBER || !exact) throw std::runtime_error("expected integer"); if (n < (std::numeric_limits<int>::min)() || n > (std::numeric_limits<int>::max)()) throw std::runtime_error("integer out of range"); int v = static_cast<int>(n); WriteProp(*target.prop, target.object, &v); break; }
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
    if (key == "Destroy") {
        if (!IsInGameThread()) throw std::runtime_error("actor access requires the game thread");
        const auto found=Actors().find(h.id); if(found==Actors().end() || found->second.generation!=h.generation || (!found->second.active && !found->second.pendingWorld)) throw std::runtime_error("destroyed actor");
        lua_pushcfunction(state, Protected<ActorDestroy>); return 1;
    }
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
UWorld& BoundWorld(lua_State* state) {
    if (!IsInGameThread()) throw std::runtime_error("world access requires the game thread");
    const auto id = static_cast<std::uint64_t>(lua_tointeger(state, lua_upvalueindex(1)));
    const auto found = WorldTokens().find(id);
    if (found == WorldTokens().end()) throw std::runtime_error("world has ended");
    return *found->second;
}
int InputDown(lua_State* state) { lua_pushboolean(state, BoundWorld(state).GetInput().Key(static_cast<int>(luaL_checkinteger(state, 1)))); return 1; }
int InputPressed(lua_State* state) { lua_pushboolean(state, BoundWorld(state).GetInput().KeyPressed(static_cast<int>(luaL_checkinteger(state, 1)))); return 1; }
int InputMouseDown(lua_State* state) { lua_pushboolean(state, BoundWorld(state).GetInput().MouseButton(static_cast<int>(luaL_checkinteger(state, 1)))); return 1; }
int InputMousePressed(lua_State* state) { lua_pushboolean(state, BoundWorld(state).GetInput().MousePressed(static_cast<int>(luaL_checkinteger(state, 1)))); return 1; }
int InputMousePosition(lua_State* state) {
    const auto pos = BoundWorld(state).GetInput().Cursor(); lua_createtable(state, 0, 2);
    lua_pushnumber(state, pos.x); lua_setfield(state, -2, "x"); lua_pushnumber(state, pos.y); lua_setfield(state, -2, "y"); return 1;
}
int CameraLocation(lua_State* state) { auto& world = BoundWorld(state); auto v=ReadValue<glm::vec3>(state, 1); world.UseScriptCamera(); world.FollowLuaActor({}, {}); world.GetCamera().eye = v; return 0; }
int CameraRotation(lua_State* state) { auto v = ReadValue<glm::vec3>(state, 1); auto& world=BoundWorld(state); world.UseScriptCamera(); world.GetCamera().SetOrientation(v.y, v.x); return 0; }
int CameraLookAt(lua_State* state) {
    auto& world = BoundWorld(state); auto& camera = world.GetCamera(); auto direction = ReadValue<glm::vec3>(state, 1) - camera.eye;
    if (glm::length(direction) < 1.e-6f) throw std::runtime_error("camera target equals location");
    direction = glm::normalize(direction);
    world.UseScriptCamera(); camera.SetOrientation(glm::degrees(std::atan2(direction.x, -direction.z)), glm::degrees(std::asin(direction.y))); return 0;
}
int CameraFollow(lua_State* state) {
    auto& world = BoundWorld(state); auto handle = Check<FLuaActorHandle>(state, 1, ActorMeta);
    if (Resolve(handle).GetWorld() != &world) throw std::runtime_error("actor belongs to another world");
    const auto offset=ReadValue<glm::vec3>(state, 2); world.UseScriptCamera(); world.FollowLuaActor(handle, offset); return 0;
}
int WorldSpawn(lua_State* state) {
    auto& world = BoundWorld(state); const char* type = Key(state, 1);
    glm::vec3 location{}; bool hasLocation = false;
    if (lua_istable(state, 2)) { lua_getfield(state, 2, "Location"); if (!lua_isnil(state, -1)) { location=ReadValue<glm::vec3>(state, -1); hasLocation=true; } lua_pop(state, 1); }
    FLuaActorHandle handle;
    {
        std::unique_ptr<AActor> actor(CreateBasicActor(type));
        if (!actor) actor.reset(FActorFactory::Create(type));
        if (!actor) throw std::runtime_error("unknown actor type");
        if (hasLocation) actor->SetActorLocation(location);
        handle = world.QueueLuaSpawn(actor.get()); actor.release();
    }
    PushLuaActorHandle(state, handle); return 1;
}
int WorldFind(lua_State* state) {
    auto& world = BoundWorld(state); const auto* name = Key(state, 1);
    for (auto* actor : world.GetScene().Actors) if (actor->name == name && HasLuaActorHandle(*actor)) { PushLuaActorHandle(state, MakeLuaActorHandle(*actor)); return 1; }
    lua_pushnil(state); return 1;
}
int WorldFindAll(lua_State* state) {
    auto& world = BoundWorld(state); const auto* type = Key(state, 1); lua_newtable(state); int index = 1;
    for (auto* actor : world.GetScene().Actors) if (std::string_view(actor->TypeName()) == type && HasLuaActorHandle(*actor)) { PushLuaActorHandle(state, MakeLuaActorHandle(*actor)); lua_rawseti(state, -2, index++); }
    return 1;
}
int PhysicsRaycast(lua_State* state) {
    auto& world = BoundWorld(state);
    const auto origin = ReadValue<glm::vec3>(state, 1); auto direction = ReadValue<glm::vec3>(state, 2);
    const double maxDistance = luaL_checknumber(state, 3);
    const float length = glm::length(direction);
    if (!std::isfinite(length) || length < 1.e-6f || !std::isfinite(maxDistance) || maxDistance < 0 ||
        !std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) throw std::runtime_error("invalid ray");
    AActor* ignored=nullptr;
    if(!lua_isnoneornil(state,4)) {
        if(!lua_istable(state,4)) throw std::runtime_error("ray options must be a table");
        lua_getfield(state,4,"Ignore"); if(!lua_isnil(state,-1)) { ignored=&Resolve(Check<FLuaActorHandle>(state,-1,ActorMeta)); if(ignored->GetWorld()!=&world) throw std::runtime_error("ignored actor belongs to another world"); } lua_pop(state,1);
    }
    direction /= length;
    float nearest = static_cast<float>(maxDistance); glm::vec3 normal{}; FLuaActorHandle result{};
    {
        const auto bodies = world.GetPhysics().GatherBodies(world.GetScene());
        for (const auto& body : bodies) {
            if (!body.actor || body.actor==ignored || !HasLuaActorHandle(*body.actor)) continue;
            float distance = 0.f; glm::vec3 hitNormal = -direction; bool hit = false;
            if (body.shape == static_cast<int>(EShape::Sphere)) {
                const auto delta = origin - body.center; const float c = glm::dot(delta, delta) - body.extent.x * body.extent.x;
                if (c <= 0) hit = true;
                else { const float b = glm::dot(delta, direction), disc = b*b-c;
                    if (disc >= 0) { distance = -b - std::sqrt(disc); hit = distance >= 0; if (hit) hitNormal = glm::normalize(origin + direction * distance - body.center); }
                }
            } else if (body.shape == static_cast<int>(EShape::Box)) {
                float enter = 0.f, exit = nearest; hit = true;
                for (int axis=0; axis<3; ++axis) {
                    const float lo = body.center[axis] - body.extent[axis], hi = body.center[axis] + body.extent[axis];
                    if (std::abs(direction[axis]) < 1.e-8f) { if (origin[axis] < lo || origin[axis] > hi) { hit = false; break; } continue; }
                    float a = (lo-origin[axis])/direction[axis], b = (hi-origin[axis])/direction[axis];
                    float sign = -1.f; if (a>b) { std::swap(a,b); sign=1.f; }
                    if (a > enter) { enter=a; hitNormal=glm::vec3(0.f); hitNormal[axis]=sign; }
                    exit = (std::min)(exit,b); if (enter>exit) { hit=false; break; }
                }
                distance=enter;
            }
            if (hit && distance <= nearest) { nearest=distance; normal=hitNormal; result=MakeLuaActorHandle(*body.actor); }
        }
    }
    if (!result.id) { lua_pushnil(state); return 1; }
    lua_createtable(state, 0, 4);
    PushLuaActorHandle(state, result); lua_setfield(state, -2, "Actor");
    PushValue(state, origin + direction * nearest); lua_setfield(state, -2, "Location");
    PushValue(state, normal); lua_setfield(state, -2, "Normal");
    lua_pushnumber(state, nearest); lua_setfield(state, -2, "Distance"); return 1;
}
UWorld& AudioWorld(AudioHandle handle) {
    if (!IsInGameThread()) throw std::runtime_error("audio access requires the game thread");
    const auto found = WorldTokens().find(handle.world);
    if (found == WorldTokens().end()) throw std::runtime_error("world has ended");
    return *found->second;
}
int AudioStop(lua_State* state) {
    const auto handle = Check<AudioHandle>(state, 1, AudioMeta); auto& world = AudioWorld(handle);
    if (auto* audio = world.GetAudioSubsystem()) audio->Stop(handle.voice); return 0;
}
int AudioVolume(lua_State* state) {
    const auto handle = Check<AudioHandle>(state, 1, AudioMeta); auto& world = AudioWorld(handle);
    const float volume = static_cast<float>(luaL_checknumber(state, 2));
    if (auto* audio = world.GetAudioSubsystem()) audio->SetVolume(handle.voice, volume);
    else if (!std::isfinite(volume) || volume < 0.f || volume > 1.f) throw std::runtime_error("volume must be between 0 and 1");
    return 0;
}
int AudioIndex(lua_State* state) {
    const auto handle = Check<AudioHandle>(state, 1, AudioMeta); (void)AudioWorld(handle);
    const std::string_view key(Key(state, 2));
    if (key == "Stop") lua_pushcfunction(state, Protected<AudioStop>);
    else if (key == "SetVolume") lua_pushcfunction(state, Protected<AudioVolume>);
    else lua_pushnil(state); return 1;
}
int AudioPlay(lua_State* state) {
    auto& world = BoundWorld(state); const auto* path = Key(state, 1);
    const float volume = lua_isnoneornil(state, 2) ? 1.f : static_cast<float>(luaL_checknumber(state, 2));
    if (!std::isfinite(volume) || volume < 0.f || volume > 1.f) throw std::runtime_error("volume must be between 0 and 1");
    std::uint64_t voice=0;
    if (auto* audio = world.GetAudioSubsystem()) voice=audio->Play(std::filesystem::u8path(path), volume, world.RenderHistoryId);
    else { static bool warned=false; if (!warned) { std::fprintf(stderr,"[Audio] No audio service; playback is disabled.\n"); warned=true; } }
    const auto token=static_cast<std::uint64_t>(lua_tointeger(state, lua_upvalueindex(1)));
    PushHandle(state, AudioHandle{token,voice}, AudioMeta); return 1;
}
void WorldFunction(lua_State* state, std::uint64_t id, const char* name, lua_CFunction fn) {
    lua_pushinteger(state, static_cast<lua_Integer>(id)); lua_pushcclosure(state, fn, 1); lua_setfield(state, -2, name);
}
int keyRegistryKey;
int ImmutableKey(lua_State* state) { return luaL_error(state,"Key is read-only"); }
void PushSharedKeys(lua_State* state) {
    lua_rawgetp(state,LUA_REGISTRYINDEX,&keyRegistryKey);
    if(!lua_isnil(state,-1)) return;
    lua_pop(state,1); lua_newtable(state);
    for (int key=GLFW_KEY_A;key<=GLFW_KEY_Z;++key) { char name[2]={static_cast<char>(key),0}; lua_pushinteger(state,key); lua_setfield(state,-2,name); }
    for (int key=GLFW_KEY_0;key<=GLFW_KEY_9;++key) { char name[2]={static_cast<char>(key),0}; lua_pushinteger(state,key); lua_setfield(state,-2,name); }
    const struct { const char* name; int key; } keys[]={{"Space",GLFW_KEY_SPACE},{"Enter",GLFW_KEY_ENTER},{"Escape",GLFW_KEY_ESCAPE},{"Left",GLFW_KEY_LEFT},{"Right",GLFW_KEY_RIGHT},{"Up",GLFW_KEY_UP},{"Down",GLFW_KEY_DOWN},{"Tab",GLFW_KEY_TAB},{"LeftShift",GLFW_KEY_LEFT_SHIFT},{"RightShift",GLFW_KEY_RIGHT_SHIFT}};
    for(const auto& key:keys) { lua_pushinteger(state,key.key); lua_setfield(state,-2,key.name); }
    lua_newtable(state); lua_newtable(state); lua_pushvalue(state,-3); lua_setfield(state,-2,"__index");
    lua_pushcfunction(state,ImmutableKey); lua_setfield(state,-2,"__newindex"); lua_pushboolean(state,0); lua_setfield(state,-2,"__metatable"); lua_pushboolean(state,1); lua_setfield(state,-2,"__rawset_locked");
    lua_setmetatable(state,-2); lua_remove(state,-2); lua_pushvalue(state,-1); lua_rawsetp(state,LUA_REGISTRYINDEX,&keyRegistryKey);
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
    Metatable(state, AudioMeta, Protected<AudioIndex>, nullptr);
    PushSharedKeys(state); lua_pop(state,1);
    return 0;
}
}
void RegisterLuaActor(AActor& actor) {
    const auto existing = ActorIds().find(&actor);
    if (existing != ActorIds().end()) {
        auto& record = Actors().at(existing->second.id);
        if (record.active) throw std::logic_error("actor is already registered for scripting");
        record.active = true; return;
    }
    ReserveLuaActor(actor);
    Actors().at(ActorIds().at(&actor).id).active = true;
}
FLuaActorHandle ReserveLuaActor(AActor& actor) {
    if (ActorIds().find(&actor) != ActorIds().end()) throw std::logic_error("actor is already registered for scripting");
    const auto id = nextId.fetch_add(1, std::memory_order_relaxed);
    FLuaActorHandle handle{id, id}; Actors().emplace(id, Record{&actor, id, false});
    try { ActorIds().emplace(&actor, handle); } catch (...) { Actors().erase(id); throw; }
    return handle;
}
void SetLuaReservedWorld(FLuaActorHandle h,UWorld& world) { auto found=Actors().find(h.id); if(found==Actors().end() || found->second.generation!=h.generation || found->second.active) throw std::runtime_error("invalid reserved actor"); found->second.pendingWorld=&world; }
void UnregisterLuaActor(AActor& actor) noexcept {
    const auto found = ActorIds().find(&actor); if (found == ActorIds().end()) return;
    Actors().erase(found->second.id); ActorIds().erase(found);
}
FLuaActorHandle MakeLuaActorHandle(AActor& actor) {
    const auto found = ActorIds().find(&actor); if (found == ActorIds().end()) throw std::runtime_error("destroyed actor"); return found->second;
}
bool HasLuaActorHandle(AActor& actor) noexcept { return ActorIds().find(&actor) != ActorIds().end(); }
AActor* FindLuaActor(FLuaActorHandle handle) noexcept { return Find(handle); }
UWorld* FindLuaWorld(std::uint64_t worldId) noexcept { const auto found=Worlds().find(worldId); return found==Worlds().end()?nullptr:found->second.world; }
std::uint64_t LuaWorldToken(std::uint64_t worldId) { const auto found=Worlds().find(worldId); if(found==Worlds().end()) throw std::runtime_error("world has ended"); return found->second.token; }
UWorld* ResolveLuaWorldToken(std::uint64_t token) noexcept { const auto found=WorldTokens().find(token); return found==WorldTokens().end()?nullptr:found->second; }
void RegisterLuaWorld(UWorld& world) {
    if (Worlds().find(world.RenderHistoryId) != Worlds().end()) return;
    const auto token = nextWorldToken.fetch_add(1, std::memory_order_relaxed);
    WorldTokens().emplace(token, &world);
    try { Worlds().emplace(world.RenderHistoryId, WorldRecord{&world, token}); }
    catch (...) { WorldTokens().erase(token); throw; }
}
void UnregisterLuaWorld(UWorld& world) noexcept {
    const auto found = Worlds().find(world.RenderHistoryId);
    if (found == Worlds().end()) return;
    WorldTokens().erase(found->second.token); Worlds().erase(found);
}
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
void PushLuaWorldBindings(lua_State* state, std::uint64_t id) {
    if (!ResolveLuaWorldToken(id)) throw std::runtime_error("world has ended");
    const int environment = lua_absindex(state, -1);
    lua_newtable(state);
    WorldFunction(state, id, "IsKeyDown", Protected<InputDown>); WorldFunction(state, id, "WasPressed", Protected<InputPressed>);
    WorldFunction(state, id, "MousePosition", Protected<InputMousePosition>); WorldFunction(state, id, "IsMouseDown", Protected<InputMouseDown>); WorldFunction(state, id, "WasMousePressed", Protected<InputMousePressed>);
    lua_setfield(state, environment, "Input");
    PushSharedKeys(state);
    lua_setfield(state, environment, "Key");
    lua_newtable(state); WorldFunction(state, id, "SetLocation", Protected<CameraLocation>); WorldFunction(state, id, "SetRotation", Protected<CameraRotation>); WorldFunction(state, id, "LookAt", Protected<CameraLookAt>); WorldFunction(state, id, "Follow", Protected<CameraFollow>); lua_setfield(state, environment, "Camera");
    lua_newtable(state); WorldFunction(state, id, "Spawn", Protected<WorldSpawn>); WorldFunction(state, id, "Find", Protected<WorldFind>); WorldFunction(state, id, "FindAll", Protected<WorldFindAll>); lua_setfield(state, environment, "World");
    lua_newtable(state); WorldFunction(state, id, "Raycast", Protected<PhysicsRaycast>); lua_setfield(state, environment, "Physics");
    lua_newtable(state); WorldFunction(state, id, "Play", Protected<AudioPlay>); lua_setfield(state, environment, "Audio");
}
