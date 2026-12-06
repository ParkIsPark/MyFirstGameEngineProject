#pragma once
#include <filesystem>
#include <string>

namespace FEnginePaths
{
bool IsEngineVirtualPath(const std::string& ref);
std::string ResolveEngineContent(const std::string& virtualPath);
std::filesystem::path RelativeOrAbsolute(const std::filesystem::path& path,
                                         const std::filesystem::path& base);
}
