

#ifndef GAME_BUILD
#include "FUIApplication.h"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "ImGuizmo.h"
#include <filesystem>
#include <windows.h>
#include <system_error>
#include "UI/FEditorTheme.h"

void FUIApplication::Init(GLFWwindow* window)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    std::error_code ec;
    std::filesystem::create_directories("Config", ec);
    ImGui::GetIO().IniFilename = "Config/EditorLayout.ini";
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    EditorTheme::Apply();
    EditorTheme::LoadFonts();
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330");
}

void FUIApplication::Shutdown()
{
    EditorTheme::ResetFonts();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
}

void FUIApplication::BeginFrame()
{
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    ImGuizmo::BeginFrame();
}

void FUIApplication::EndFrame()
{
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

namespace EditorTheme {
namespace {
ImFont* body = nullptr; ImFont* bold = nullptr; ImFont* icons = nullptr;
std::filesystem::path FindFontDirectory()
{
    namespace fs = std::filesystem;
    auto find = [](const fs::path& root) -> fs::path {
        const fs::path dir = root / "Engine/Editor/External/fonts";
        std::error_code ec;
        return fs::is_directory(dir, ec) ? dir : fs::path{};
    };
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    if (!ec) if (auto dir = find(cwd); !dir.empty()) return dir;
    wchar_t exe[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (length && length < MAX_PATH) {
        fs::path dir = fs::path(exe).parent_path();
        for (;;) {
            if (auto fonts = find(dir); !fonts.empty()) return fonts;
            const fs::path parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
    }
#ifdef ENGINE_ROOT_DIR
    if (auto dir = find(fs::path(ENGINE_ROOT_DIR)); !dir.empty()) return dir;
#endif
    return {};
}
}
void ResetFonts() { body = bold = icons = nullptr; }
void Apply()
{
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    auto c = [](int r,int g,int b,float a=1.0f) { return ImVec4(r/255.f,g/255.f,b/255.f,a); };
    s.WindowRounding = s.FrameRounding = s.TabRounding = 4.f;
    s.FrameBorderSize = 1.f; s.DockingSeparatorSize = 2.f; s.TabBarOverlineSize = 2.f;
    s.FramePadding = ImVec2(8, 3); s.TabBarBorderSize = 0.f;
    s.Colors[ImGuiCol_WindowBg] = s.Colors[ImGuiCol_ChildBg] = s.Colors[ImGuiCol_TabSelected] = c(30,30,30);
    s.Colors[ImGuiCol_DockingEmptyBg] = s.Colors[ImGuiCol_Separator] = c(14,14,14);
    s.Colors[ImGuiCol_MenuBarBg] = s.Colors[ImGuiCol_Tab] = s.Colors[ImGuiCol_TabDimmed] = c(22,22,22);
    s.Colors[ImGuiCol_TitleBg] = s.Colors[ImGuiCol_TitleBgActive] = s.Colors[ImGuiCol_TitleBgCollapsed] = c(22,22,22);
    s.Colors[ImGuiCol_TabDimmedSelected] = c(30,30,30); s.Colors[ImGuiCol_TabHovered] = c(35,35,35);
    s.Colors[ImGuiCol_Header] = c(38,38,38); s.Colors[ImGuiCol_HeaderHovered] = c(46,46,46);
    s.Colors[ImGuiCol_HeaderActive] = c(44,90,158); s.Colors[ImGuiCol_FrameBg] = c(20,20,20);
    s.Colors[ImGuiCol_Border] = c(46,46,46); s.Colors[ImGuiCol_Button] = c(42,42,42);
    s.Colors[ImGuiCol_Text] = c(214,214,214); s.Colors[ImGuiCol_TextDisabled] = c(85,85,85);
    s.Colors[ImGuiCol_CheckMark] = s.Colors[ImGuiCol_SliderGrab] = s.Colors[ImGuiCol_TabSelectedOverline] = c(61,139,255);
    s.Colors[ImGuiCol_TabDimmedSelectedOverline] = c(61,139,255,.5f);
}
void LoadFonts()
{
    ResetFonts();
    ImGuiIO& io = ImGui::GetIO();
    const std::filesystem::path fonts = FindFontDirectory();
    const auto regular = fonts / "Inter-Regular.ttf";
    const auto semibold = fonts / "Inter-SemiBold.ttf";
    const auto lucide = fonts / "lucide.ttf";
    auto available = [&](const std::filesystem::path& path) {
        std::error_code ec;
        return !fonts.empty() && std::filesystem::is_regular_file(path, ec);
    };
    if (available(regular)) body = io.Fonts->AddFontFromFileTTF(regular.u8string().c_str(), 13.f);
    if (!body) body = io.Fonts->AddFontDefault();
    static const ImWchar iconRange[] = { 0xe000, 0xf8ff, 0 };
    ImFontConfig merge; merge.MergeMode = true; merge.GlyphOffset.y = 2.f;
    if (available(lucide)) icons = io.Fonts->AddFontFromFileTTF(lucide.u8string().c_str(), 16.f, &merge, iconRange);
    const char* korean = "C:/Windows/Fonts/malgun.ttf";
    if (std::filesystem::exists(korean)) io.Fonts->AddFontFromFileTTF(korean, 13.f, &merge, io.Fonts->GetGlyphRangesKorean());
    if (available(semibold)) bold = io.Fonts->AddFontFromFileTTF(semibold.u8string().c_str(), 13.f);
    if (!bold) bold = body; if (!icons) icons = body;
    io.FontDefault = body;
}
ImFont* Body() { return body; }
ImFont* Bold() { return bold; }
ImFont* Icons() { return icons; }
}

#endif // GAME_BUILD
