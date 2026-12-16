#pragma once
#include <filesystem>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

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

    class Queue {
    public:
        using Picker = std::function<std::filesystem::path(bool)>;
        bool HasPending() const { return hasPending_; }
        void Request(std::uint32_t id, const void* owner, bool lua);
        void Run(const Picker& picker, std::string& status);
        std::filesystem::path Consume(std::uint32_t id, const void* owner);
        void DiscardResult();
    private:
        struct Entry { std::uint32_t id=0; const void* owner=nullptr; bool lua=false; std::filesystem::path path; };
        Entry pending_, result_;
        bool hasPending_=false, hasResult_=false;
    };
}
