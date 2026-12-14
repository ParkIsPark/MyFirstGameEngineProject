#pragma once
#include <functional>
#include <string>
#include "../../Core/Reflection/FClassInfo.h"
bool DrawReflectedDetails(void* object, const std::string& type, EClassKind kind, const std::function<bool(const char*)>& filter, const std::function<void()>& beginEdit, const std::function<void()>& endEdit = {});
