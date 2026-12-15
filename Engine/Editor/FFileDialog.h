#pragma once
#include <filesystem>
#include <cstddef>

// ---------------------------------------------------------------------------
// FFileDialog — native Win32 "Open File" dialog (GetOpenFileName), isolated in
// its own translation unit so <windows.h>/<commdlg.h> never leak their macros
// (min/max/APIENTRY) into the GL/ImGui editor code. comdlg32 is linked via a
// #pragma comment, so no .vcxproj/.props change is needed.
// ---------------------------------------------------------------------------
namespace FFileDialog
{
    // Parse a bounded, single-selection OPENFILENAMEW buffer.
    std::filesystem::path ParseSingleSelection(const wchar_t* buffer, std::size_t capacity);
    // Opens the OS file picker filtered to supported Content assets.
    // Returns the chosen absolute path, or "" if the user cancelled.
    std::filesystem::path OpenAsset();
    // Lua-only picker used by Script Component assignment/import.
    std::filesystem::path OpenLuaScript();
}
