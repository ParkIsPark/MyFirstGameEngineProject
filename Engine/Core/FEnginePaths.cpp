#include "FEnginePaths.h"
#include <filesystem>
#include <windows.h>

namespace FEnginePaths
{
std::filesystem::path RelativeOrAbsolute(const std::filesystem::path& path,
                                         const std::filesystem::path& base)
{
    namespace fs = std::filesystem;
    auto normalized = [](const fs::path& value) {
        const fs::path absolute = fs::absolute(value).lexically_normal();
        std::error_code ec;
        const fs::path canonical = fs::weakly_canonical(absolute, ec);
        return ec ? absolute : canonical.lexically_normal();
    };
    const fs::path absolute = normalized(path);
    const fs::path root = normalized(base);
    auto child = absolute.begin();
    for (auto parent = root.begin(); parent != root.end(); ++parent, ++child)
    {
        if (child == absolute.end()) return absolute;
        const std::wstring a = child->native();
        const std::wstring b = parent->native();
        if (CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) != CSTR_EQUAL)
            return absolute;
    }
    fs::path relative;
    for (; child != absolute.end(); ++child) relative /= *child;
    return relative.empty() ? absolute : relative;
}

bool IsEngineVirtualPath(const std::string& ref)
{
    return ref.rfind("/Engine/", 0) == 0;
}

std::string ResolveEngineContent(const std::string& ref)
{
    if (!IsEngineVirtualPath(ref)) return {};
    namespace fs = std::filesystem;
    const fs::path relative = ref.substr(8);
    auto find = [&](const fs::path& root) -> std::string {
        const fs::path candidate = root / "Engine" / "Content" / relative;
        std::error_code ec;
        return fs::is_regular_file(candidate, ec) ? candidate.generic_string() : std::string();
    };
    if (auto path = find(fs::current_path()); !path.empty()) return path;
    wchar_t exe[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n && n < MAX_PATH)
    {
        fs::path dir = fs::path(exe).parent_path();
        for (;;)
        {
            if (auto path = find(dir); !path.empty()) return path;
            const fs::path parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
    }
#ifdef ENGINE_ROOT_DIR
    return find(fs::path(ENGINE_ROOT_DIR));
#else
    return {};
#endif
}
}
