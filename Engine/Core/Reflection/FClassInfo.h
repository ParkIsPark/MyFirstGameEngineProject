#pragma once
#include "../EngineAPI.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <type_traits>

enum class EPropType { Float, Int, Bool, Vec3, Color, String };
enum EPropFlags : uint32_t { PF_Editable=1, PF_Saved=2, PF_Script=4, PF_CustomUI=8, PF_CustomSerialized=16 };
struct FPropInfo { const char* name; EPropType type; size_t offset; uint32_t flags; void (*onChanged)(void*); };
struct FClassInfo { const char* name; const char* parent; std::vector<FPropInfo> props; };
template<class T> constexpr EPropType TypeOf() {
    if constexpr (std::is_same_v<T,float>) return EPropType::Float;
    else if constexpr (std::is_same_v<T,int>) return EPropType::Int;
    else if constexpr (std::is_same_v<T,bool>) return EPropType::Bool;
    else if constexpr (std::is_same_v<T,glm::vec3>) return EPropType::Vec3;
    else if constexpr (std::is_same_v<T,glm::vec4>) return EPropType::Color;
    else if constexpr (std::is_same_v<T,std::string>) return EPropType::String;
    else { static_assert(!sizeof(T), "Unsupported reflected property type"); }
}
ENGINE_API bool RegisterClassInfo(FClassInfo* info, FModuleHandle owner = nullptr);
ENGINE_API void UnregisterClassInfoModule(FModuleHandle owner);
ENGINE_API const FClassInfo* FindClassInfo(const std::string& typeName);
ENGINE_API std::vector<const FPropInfo*> AllProps(const std::string& typeName);
ENGINE_API void NotifyPropChanged(const FPropInfo& prop, void* self);

ENGINE_API void WriteProp(const FPropInfo& prop, void* self, const void* value);
