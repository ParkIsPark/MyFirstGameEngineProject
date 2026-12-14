#pragma once
#include <functional>
#include <string>
void DrawReflectedDetails(void* object, const std::string& type, const std::function<bool(const char*)>& filter, const std::function<void()>& beginEdit);
