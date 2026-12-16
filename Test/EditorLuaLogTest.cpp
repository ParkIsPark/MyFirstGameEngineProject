#include "EditorEngine.h"
#include "UScriptSubsystem.h"
#include "imgui.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <crtdbg.h>

struct FEditorDeletionTestAccess {
    static void Run() {
        const auto root = std::filesystem::temp_directory_path() /
            ("editor-lua-log-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root / "Content/Scripts");
        { std::ofstream out(root / "Content/Scripts/Bad.lua"); out << "function BeginPlay() error('bad actor') end"; }
        { std::ofstream out(root / "Content/Scripts/Good.lua"); out << "function BeginPlay() Engine.Log('healthy actor') end"; }
        {
            EditorEngine editor;
            auto* scripts = editor.subsystems_.Get<UScriptSubsystem>();
            assert(scripts); scripts->SetProjectRoot(root); scripts->Init();
            auto bad = scripts->CreateScriptInstance("Content/Scripts/Bad.lua", "Actor=\"Broken\"");
            auto good = scripts->CreateScriptInstance("Content/Scripts/Good.lua", "Actor=\"Healthy\"");
            if (!bad || !good) { std::fprintf(stderr, "instances: bad=%d good=%d\n", !!bad, !!good); std::exit(1); }
            const bool badResult = bad->BeginPlay(), goodResult = good->BeginPlay();
            if (badResult || !goodResult) { std::fprintf(stderr, "callbacks: bad=%d good=%d\n", badResult, goodResult); std::exit(1); }
            const auto log = editor.buildMgr_.Snapshot();
            bool failure = false, healthy = false;
            for (const auto& line : log) {
                failure |= line.find("Actor=\"Broken\"") != std::string::npos && line.find("Path=\"Content/Scripts/Bad.lua\"") != std::string::npos && line.find("Phase=BeginPlay") != std::string::npos && line.find("stack traceback") != std::string::npos;
                healthy |= line.find("healthy actor") != std::string::npos;
            }
            assert(failure && healthy);

            ImGui::CreateContext();
            auto& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.DisplaySize = {800, 600};
            unsigned char* pixels = nullptr;
            int width = 0, height = 0;
            io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
            editor.showOutputLog_ = true;
            editor.buildMgr_.Append(std::string(16000, '\n'));
            const auto draw = [&] { ImGui::NewFrame(); editor.DrawOutputLog(); ImGui::EndFrame(); };
            draw();
            const auto snapshot = editor.outputLogSnapshot_;
            const auto* entries = editor.outputLogEntries_.data();
            assert(snapshot && editor.outputLogEntries_.size() == snapshot->size() && editor.outputLogRowCount_ > 16000);
            draw();
            assert(editor.outputLogSnapshot_ == snapshot && editor.outputLogEntries_.data() == entries);
            editor.buildMgr_.Clear();
            draw();
            assert(editor.outputLogSnapshot_ != snapshot && editor.outputLogEntries_.empty() && editor.outputLogRowCount_ == 0);
            editor.buildMgr_.Append("[Editor] backlog entry");
            draw();
            const std::weak_ptr evicted = editor.outputLogSnapshot_->front();
            editor.buildMgr_.Clear();
            assert(!evicted.expired());
            editor.showOutputLog_ = false;
            draw();
            assert(!editor.outputLogSnapshot_ && evicted.expired());
            editor.showOutputLog_ = true;
            editor.buildMgr_.Append("[Editor] entry after close");
            draw();
            assert(editor.outputLogSnapshot_->size() == 1 && editor.outputLogEntries_.size() == 1);
            ImGui::DestroyContext();
        }
        std::filesystem::remove(root / "Content/Scripts/Bad.lua");
        std::filesystem::remove(root / "Content/Scripts/Good.lua");
        std::filesystem::remove(root / "Content/Scripts");
        std::filesystem::remove(root / "Content");
        std::filesystem::remove(root);
    }
};
int main() { _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE); _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR); FEditorDeletionTestAccess::Run(); }
