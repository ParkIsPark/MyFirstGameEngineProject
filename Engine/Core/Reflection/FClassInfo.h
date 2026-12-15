#pragma once
#include "../EngineAPI.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <type_traits>
#include <typeinfo>

enum class EPropType { Float, Int, Bool, Vec3, Color, String };
enum EPropFlags : uint32_t { PF_Editable=1, PF_Saved=2, PF_Script=4, PF_CustomUI=8, PF_CustomSerialized=16 };
struct FPropInfo { const char* name; EPropType type; size_t offset; uint32_t flags; void (*onChanged)(void*); void (*reset)(void*) = nullptr; };
class AActor;
class UActorComponent;
class UWorldSubsystem;
enum class EClassKind { Actor, Component, WorldSubsystem };
struct FClassInfo {
    const char* name; const char* parent; std::vector<FPropInfo> props; EClassKind kind;
    void* (*fromActor)(AActor*); void* (*fromComponent)(UActorComponent*);
    const std::type_info* cppType;
    const char* sourceFile = nullptr;
    void* (*fromWorldSubsystem)(UWorldSubsystem*) = nullptr;
};
struct FResolvedProp { const FClassInfo* declaring; const FPropInfo* prop; };
template<class T> constexpr EPropType TypeOf() {
    if constexpr (std::is_same_v<T,float>) return EPropType::Float;
    else if constexpr (std::is_same_v<T,int>) return EPropType::Int;
    else if constexpr (std::is_same_v<T,bool>) return EPropType::Bool;
    else if constexpr (std::is_same_v<T,glm::vec3>) return EPropType::Vec3;
    else if constexpr (std::is_same_v<T,glm::vec4>) return EPropType::Color;
    else if constexpr (std::is_same_v<T,std::string>) return EPropType::String;
    else { static_assert(!sizeof(T), "Unsupported reflected property type"); }
}
// nullptr is reserved for engine static registrations. Game DLLs use FModuleRegistrar during Startup.
ENGINE_API bool RegisterClassInfo(FClassInfo* info, FModuleHandle owner);
ENGINE_API void UnregisterClassInfoModule(FModuleHandle owner);
ENGINE_API const FClassInfo* FindClassInfo(const std::string& typeName, EClassKind kind);
ENGINE_API std::vector<const FPropInfo*> AllProps(const std::string& typeName, EClassKind kind);
ENGINE_API std::vector<FResolvedProp> ResolveProps(const std::string& typeName, EClassKind kind);
ENGINE_API void DiagnoseReflectionType(const std::string& name, EClassKind kind, const std::type_info& actual);
ENGINE_API void ReportReflectionCastFailure(const FClassInfo& info, const std::type_info& actual);
ENGINE_API void NotifyPropChanged(const FPropInfo& prop, void* self);

ENGINE_API void WriteProp(const FPropInfo& prop, void* self, const void* value);
ENGINE_API bool ResetProp(const FPropInfo& prop, void* self);
