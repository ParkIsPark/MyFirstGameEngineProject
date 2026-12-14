#pragma once
#include "FClassInfo.h"
#include <cstddef>
#define REFLECT_BEGIN(Class, ParentClass) FClassInfo* Class::StaticClassInfo() { using ReflectClass=Class; static FClassInfo info{#Class, #ParentClass, {
#define PROP(member, flags) {#member, TypeOf<decltype(ReflectClass::member)>(), offsetof(ReflectClass, member), flags, nullptr},
#define PROP_CB(member, flags, callback) {#member, TypeOf<decltype(ReflectClass::member)>(), offsetof(ReflectClass, member), flags, callback},
#define REFLECT_END() }}; return &info; }
