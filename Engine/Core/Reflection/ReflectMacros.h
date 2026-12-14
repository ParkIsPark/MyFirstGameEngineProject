#pragma once
#include "FClassInfo.h"
#include "../../World/AActor.h"
#include "../../World/UActorComponent.h"
#include <cstddef>
template<class T> FClassInfo MakeClassInfo(const char* name, const char* parent, std::vector<FPropInfo> props) {
    if constexpr (std::is_base_of_v<AActor,T>) return {name,parent,std::move(props),EClassKind::Actor, [](AActor* p)->void* { return static_cast<T*>(p); },nullptr};
    else { static_assert(std::is_base_of_v<UActorComponent,T>); return {name,parent,std::move(props),EClassKind::Component,nullptr,[](UActorComponent* p)->void* { return static_cast<T*>(p); }}; }
}
// TypeName and parent are serialized registry names; registration occurs during module Startup.
#define REFLECT_BEGIN(Class, ParentName, TypeName) FClassInfo* Class::StaticClassInfo() { using ReflectClass=Class; static FClassInfo info=MakeClassInfo<Class>(TypeName, ParentName, {
#define PROP(member, flags) {#member, TypeOf<decltype(ReflectClass::member)>(), offsetof(ReflectClass, member), flags, nullptr},
#define PROP_CB(member, flags, callback) {#member, TypeOf<decltype(ReflectClass::member)>(), offsetof(ReflectClass, member), flags, callback},
#define REFLECT_END() }); return &info; }
