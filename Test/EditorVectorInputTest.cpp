#include "UI/FEditorWidgets.h"
#include "imgui.h"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <crtdbg.h>

int main() {
    _set_error_mode(_OUT_TO_STDERR);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE); _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    namespace fs = std::filesystem;
    const fs::path previous=fs::current_path();
    const fs::path root=fs::temp_directory_path()/("editor-vector-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root/"Config"); fs::current_path(root);
    const std::string identity="VectorInput/Value";
    std::uint64_t hash=1469598103934665603ull;
    for (unsigned char c:identity) { hash^=c; hash*=1099511628211ull; }
    char key[24]; std::snprintf(key,sizeof(key),"%016llx",static_cast<unsigned long long>(hash));
    std::ofstream("Config/EditorSnap.ini") << "[VectorLocks]\n" << key << "=1\n";
    ImGui::CreateContext(); auto& io=ImGui::GetIO(); io.IniFilename=nullptr; io.DisplaySize={500,300}; io.DeltaTime=1.f/60.f;
    unsigned char* pixels=nullptr; int w=0,h=0; io.Fonts->GetTexDataAsRGBA32(&pixels,&w,&h);
    float value[3]={1,2,4}; int commits=0, imguiCommits=0;
    bool bounded=false;
    auto frame=[&] { ImGui::NewFrame(); ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize({480,200}); ImGui::Begin("Vector test",nullptr,ImGuiWindowFlags_NoDecoration);
        EditorWidgets::DragFloatNLocked("VectorInput","Value",value,3,.05f,bounded ? -100.f : 0.f,bounded ? 100.f : 0.f);
        if (EditorWidgets::Vec3Deactivated()) ++commits;
        if (ImGui::IsItemDeactivatedAfterEdit()) ++imguiCommits;
        ImGui::End(); ImGui::EndFrame(); };
    auto keyEvent=[&](ImGuiKey key, bool down) { io.AddKeyEvent(key,down); frame(); };
    auto editX=[&] { io.AddMousePosEvent(150,18); io.AddKeyEvent(ImGuiMod_Ctrl,true); io.AddMouseButtonEvent(0,true); frame(); io.AddMouseButtonEvent(0,false); frame();
        io.AddKeyEvent(ImGuiKey_A,true); frame(); io.AddKeyEvent(ImGuiKey_A,false); io.AddKeyEvent(ImGuiMod_Ctrl,false); frame(); };
    frame(); frame(); editX();
    for (char c : std::string("0.5")) { io.AddInputCharacter(c); frame(); }
    keyEvent(ImGuiKey_Enter,true); keyEvent(ImGuiKey_Enter,false);
    if (!(value[0]==.5f && value[1]==1.f && value[2]==2.f)) return 1;
    value[0]=1; value[1]=2; value[2]=4; editX(); io.AddInputCharacter('0'); frame(); keyEvent(ImGuiKey_Escape,true); keyEvent(ImGuiKey_Escape,false);
    if (!(value[0]==1.f && value[1]==2.f && value[2]==4.f)) return 2;
    commits=imguiCommits=0; editX();
    for (char c : std::string("0.5")) { io.AddInputCharacter(c); frame(); }
    keyEvent(ImGuiKey_Tab,true); keyEvent(ImGuiKey_Tab,false); frame();
    io.AddKeyEvent(ImGuiMod_Ctrl,true); io.AddKeyEvent(ImGuiKey_A,true); frame();
    io.AddKeyEvent(ImGuiKey_A,false); io.AddKeyEvent(ImGuiMod_Ctrl,false); frame();
    io.AddInputCharacter('3'); frame(); keyEvent(ImGuiKey_Tab,true); keyEvent(ImGuiKey_Tab,false); frame();
    if (!(value[0]==1.5f && value[1]==3.f && value[2]==6.f && commits==2 && imguiCommits==2)) {
        std::fprintf(stderr,"Tab: %f %f %f, commits=%d imgui=%d\n",value[0],value[1],value[2],commits,imguiCommits); return 3;
    }
    auto typeX = [&](const char* text) {
        editX();
        for (char c : std::string(text)) { io.AddInputCharacter(c); frame(); }
        keyEvent(ImGuiKey_Enter,true); keyEvent(ImGuiKey_Enter,false);
    };
    bounded=true;
    value[0]=1.f; value[1]=2.f; value[2]=4.f;
    typeX("50");
    if (!(value[0]==25.f && value[1]==50.f && value[2]==100.f)) return 4;
    typeX("-2");
    if (!(value[0]==-2.f && value[1]==-4.f && value[2]==-8.f)) return 5;
    value[0]=0.f; value[1]=2.f; value[2]=4.f;
    typeX("3");
    if (!(value[0]==3.f && value[1]==3.f && value[2]==3.f)) return 6;
    value[0]=value[1]=value[2]=0.f;
    typeX("2");
    if (!(value[0]==2.f && value[1]==2.f && value[2]==2.f)) return 7;
    ImGui::DestroyContext(); fs::current_path(previous); fs::remove_all(root);
}
