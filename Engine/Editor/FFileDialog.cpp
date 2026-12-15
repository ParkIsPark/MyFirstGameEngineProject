#include "FFileDialog.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#pragma comment(lib, "comdlg32.lib")

namespace FFileDialog
{
    std::filesystem::path ParseSingleSelection(const wchar_t* buffer, std::size_t capacity)
    {
        if (!buffer || !capacity || !buffer[0]) return {};
        std::size_t length=0; while (length<capacity && buffer[length]) ++length;
        if (length==capacity) return {};
        return std::filesystem::path(std::wstring(buffer,length));
    }
    namespace
    {
        std::filesystem::path OpenWithFilter(const wchar_t* filter, const wchar_t* title)
        {
            wchar_t buf[32768] = {};
            OPENFILENAMEW ofn = {};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner   = GetActiveWindow();
            ofn.lpstrFilter = filter;
            ofn.lpstrFile   = buf;
            ofn.nMaxFile    = static_cast<DWORD>(sizeof(buf)/sizeof(buf[0]));
            ofn.lpstrTitle  = title;
            // OFN_NOCHANGEDIR: keep the process CWD (Content/ paths stay relative).
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

            if (GetOpenFileNameW(&ofn)) return ParseSingleSelection(buf, std::size(buf));
            return {};
        }
    }

    std::filesystem::path OpenAsset()
    {
        static const wchar_t kFilter[] =
            L"Assets (*.obj;*.fbx;*.mesh;*.world;*.material;*.lua;*.hdr;*.png;*.jpg;*.jpeg)\0*.obj;*.fbx;*.mesh;*.world;*.material;*.lua;*.hdr;*.png;*.jpg;*.jpeg\0"
            L"All Files (*.*)\0*.*\0";
        return OpenWithFilter(kFilter, L"Import Asset");
    }

    std::filesystem::path OpenLuaScript()
    {
        static const wchar_t kFilter[] =
            L"Lua Scripts (*.lua)\0*.lua\0"
            L"All Files (*.*)\0*.*\0";
        return OpenWithFilter(kFilter, L"Assign Lua Script");
    }
}
