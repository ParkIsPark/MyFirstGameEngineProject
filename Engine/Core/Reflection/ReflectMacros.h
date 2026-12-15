#pragma once
#include "FClassInfo.h"
#include "../../World/AActor.h"
#include "../../World/UActorComponent.h"
#include "../../World/UWorldSubsystem.h"
#include <cstddef>
#include <utility>
template<class T, class = void> struct THasStaticClassInfo : std::false_type {};
template<class T> struct THasStaticClassInfo<T, std::void_t<decltype(T::StaticClassInfo())>> : std::true_type {};
template<class T> const char* ReflectedParentName() {
    if constexpr (THasStaticClassInfo<T>::value) return T::StaticClassInfo()->name;
    else return "";
}
template<class T> FClassInfo MakeClassInfo(const char* name, const char* parent, const char* sourceFile, std::vector<FPropInfo> props) {
    if constexpr (std::is_base_of_v<AActor,T>) return {name,parent,std::move(props),EClassKind::Actor, [](AActor* p)->void* { return dynamic_cast<T*>(p); },nullptr,&typeid(T),sourceFile};
    else if constexpr (std::is_base_of_v<UActorComponent,T>) return {name,parent,std::move(props),EClassKind::Component,nullptr,[](UActorComponent* p)->void* { return dynamic_cast<T*>(p); },&typeid(T),sourceFile};
    else { static_assert(std::is_base_of_v<UWorldSubsystem,T>); return {name,parent,std::move(props),EClassKind::WorldSubsystem,nullptr,nullptr,&typeid(T),sourceFile,[](UWorldSubsystem* p)->void* { return dynamic_cast<T*>(p); }}; }
}
// TypeName is the serialized factory name. Game modules register in Startup.
#ifdef GAME_BUILD
#define REFLECT_SOURCE_FILE nullptr
#else
#define REFLECT_SOURCE_FILE __FILE__
#endif
#define REFLECT_BEGIN(Class, ParentClass, TypeName) FClassInfo* Class::StaticClassInfo() { using ReflectClass=Class; static_assert(std::is_base_of_v<ParentClass, Class>, "Reflected parent must be a C++ base"); static FClassInfo info=MakeClassInfo<Class>(TypeName, ReflectedParentName<ParentClass>(), REFLECT_SOURCE_FILE, {
#define PROP(member, flags) {#member, TypeOf<decltype(ReflectClass::member)>(), offsetof(ReflectClass, member), flags, nullptr},
#define PROP_CB(member, flags, callback) {#member, TypeOf<decltype(ReflectClass::member)>(), offsetof(ReflectClass, member), flags, callback},
#define PROP_DEFAULT(member, flags, value) {#member, TypeOf<decltype(ReflectClass::member)>(), offsetof(ReflectClass, member), flags, nullptr, [](void* self) { static_cast<ReflectClass*>(self)->member = value; }},
#define REFLECT_END() }); return &info; }
