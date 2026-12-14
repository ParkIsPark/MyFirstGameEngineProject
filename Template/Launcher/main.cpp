#include <filesystem>
#include <windows.h>
#include "EngineAPI.h"
extern "C" ENGINE_API int RunEditor(int argc, char** argv, const char* projectDir);
int main(int argc, char** argv) {
    wchar_t path[32768];
    const DWORD n = GetModuleFileNameW(nullptr, path, 32768);
    if (!n || n == 32768) return 1;
    auto root = std::filesystem::path(path).parent_path().parent_path().string();
    return RunEditor(argc, argv, root.c_str());
}
