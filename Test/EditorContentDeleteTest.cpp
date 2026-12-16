// Run with Test/RunStandaloneTests.ps1 -Name EditorContentDeleteTest.
#include "EditorEngine.h"
#include "AActor.h"
#include "FEditorAssetWorkflow.h"
#include "FRenderQualityCVars.h"
#include "UWorld.h"
#include "UI/FEditorTheme.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_glfw.h"
#include "ImGuizmo.h"
#define GLFW_INCLUDE_NONE
#define GLFW_DLL
#include <GLFW/glfw3.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <crtdbg.h>
#include <filesystem>
#include <fstream>

namespace {
constexpr char Asset[] = "NewWorld.world";
constexpr char Browser[] = u8"\ue0d7 Content Browser###ContentBrowser";
constexpr char BuildLog[] = u8"\ue20a Build Log###BuildLog";

// Call the installed window procedure directly. No messages are sent or posted
// to the OS, and the GLFW window stays hidden and unfocused.
void NativeKey(WPARAM key, LPARAM scanCodeBits, bool down)
{
    const auto hwnd = static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw);
    const auto wndProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC));
    assert(wndProc);
    constexpr LPARAM released = static_cast<LPARAM>(0xc0000000u);
    wndProc(hwnd, down ? WM_KEYDOWN : WM_KEYUP, key, 1 | scanCodeBits | (down ? 0 : released));
}

struct DeleteInput {
    const char* name;
    LPARAM scanCodeBits;
    bool directImGui = false;

    void Send(bool down) const
    {
        if (directImGui) ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, down);
        else NativeKey(VK_DELETE, scanCodeBits, down);
    }
};
}

struct FEditorDeletionTestAccess {
    static void Check(const std::filesystem::path& root, const DeleteInput& input, bool testTextInput)
    {
        EditorEngine editor;
        editor.editorWorld_ = new UWorld();
        auto* actor = new AActor();
        actor->name = "Selected actor";
        editor.editorWorld_->Spawn(actor);
        editor.RebuildActorNames();
        editor.selected_ = 0;
        editor.contentDir_ = root.u8string();
        editor.content_ = DiscoverEditorContent(root);

        auto frame = [&] {
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            ImGuizmo::BeginFrame();
            editor.DrawUI();
            ImGui::Render();
        };
        for (int i = 0; i < 4; ++i) frame();
        auto* browser = ImGui::FindWindowByName(Browser);
        auto* log = ImGui::FindWindowByName(BuildLog);
        assert(browser && log && browser->DockNode && browser->DockNode == log->DockNode);
        assert(editor.contentBrowserVisible_);
        ImGuiWindow* assets = nullptr;
        auto& context = *ImGui::GetCurrentContext();
        for (auto* candidate : context.Windows)
            if (candidate->ParentWindow == browser && std::string(candidate->Name).find("##assetBrowser") != std::string::npos)
                assets = candidate;
        assert(assets);

        auto& io = ImGui::GetIO();
        auto clickTile = [&] {
            // Below the toolbar, type filters and search, inside the first tile.
            io.AddMousePosEvent(assets->DC.CursorStartPos.x + 42.f, assets->DC.CursorStartPos.y + 120.f);
            frame();
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            frame();
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            frame();
            assert(editor.cbSelected_ == Asset && context.NavWindow == assets);
        };
        clickTile();

        // Num Lock on produces VK_DECIMAL for the same keypad scan code.
        NativeKey(VK_DECIMAL, 0x00530000L, true);
        frame();
        assert(ImGui::IsKeyPressed(ImGuiKey_KeypadDecimal, false));
        assert(editor.cbPendingDelete_.empty() && context.OpenPopupStack.empty());
        NativeKey(VK_DECIMAL, 0x00530000L, false);
        frame();

        if (testTextInput) {
            // F2 still routes through the same focus and opens the real inline editor.
            NativeKey(VK_F2, static_cast<LPARAM>(glfwGetKeyScancode(GLFW_KEY_F2)) << 16, true);
            frame();
            assert(editor.cbRenamePath_ == Asset);
            NativeKey(VK_F2, static_cast<LPARAM>(glfwGetKeyScancode(GLFW_KEY_F2)) << 16, false);
            for (int i = 0; i < 3; ++i) frame();
            assert(io.WantTextInput && ImGui::IsAnyItemActive());
            input.Send(true);
            frame();
            assert(editor.cbPendingDelete_.empty() && context.OpenPopupStack.empty());
            input.Send(false);
            frame();
            io.AddKeyEvent(ImGuiKey_Escape, true);
            frame();
            io.AddKeyEvent(ImGuiKey_Escape, false);
            frame();
            clickTile();
            assert(!io.WantTextInput);
        }

        input.Send(true);
        frame();
        std::fprintf(stderr, "%s: Delete=%d KeypadDecimal=%d pending=%s popups=%d\n", input.name,
            ImGui::IsKeyPressed(ImGuiKey_Delete, false), ImGui::IsKeyPressed(ImGuiKey_KeypadDecimal, false),
            editor.cbPendingDelete_.c_str(), context.OpenPopupStack.Size);
        assert(editor.cbPendingDelete_ == Asset);
        assert(context.OpenPopupStack.Size == 1 && context.OpenPopupStack[0].PopupId == browser->GetID("Delete?"));
        input.Send(false);
        frame();
        assert(!ImGui::IsKeyDown(ImGuiKey_Delete));
        auto* modal = ImGui::GetTopMostPopupModal();
        assert(modal && modal->Active && !modal->Hidden);
        const auto& actors = editor.editorWorld_->GetScene().Actors;
        assert(actors.size() == 1 && actors[0] == actor && editor.selected_ == 0);
        assert(std::filesystem::is_regular_file(root / Asset));
    }
};

int main()
{
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("editor-content-delete-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    assert(fs::create_directory(root));
    std::ofstream(root / Asset) << "WorldFormat = 3\n";
    FRenderQualityCVars::Register("Editor");
    assert(glfwInit());
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
    GLFWwindow* window = glfwCreateWindow(1280, 720, "Content Browser Delete test", nullptr, nullptr);
    assert(window && !glfwGetWindowAttrib(window, GLFW_VISIBLE));

    const DeleteInput inputs[] = {
        {"Standard extended Delete", 0x01530000L},
        {"VK_DELETE without a scan code", 0},
        {"Keypad Delete with Num Lock off", 0x00530000L},
        {"Direct ImGui Delete", 0, true},
    };
    for (const auto& input : inputs) {
        ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags = ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NoMouseCursorChange;
        EditorTheme::Apply();
        EditorTheme::LoadFonts();
        assert(io.Fonts->Build());
        assert(ImGui_ImplGlfw_InitForVulkan(window, true));
        FInputState::InstallUICallbacks(window);

        FEditorDeletionTestAccess::Check(root, input, input.scanCodeBits == 0 && !input.directImGui);

        FInputState::RemoveUICallbacks(window);
        ImGui_ImplGlfw_Shutdown();
        EditorTheme::ResetFonts();
        ImGui::DestroyContext();
    }
    glfwDestroyWindow(window);
    glfwTerminate();
    fs::remove(root / Asset);
    fs::remove(root);
}
