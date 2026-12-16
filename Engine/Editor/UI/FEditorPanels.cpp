#ifndef GAME_BUILD


#include "../EditorEngine.h"
#include "../../Serialization/FArchive.h"
#include "../../Core/Reflection/FClassInfo.h"
#include "FEditorPanels.h"
#include "FReflectedDetails.h"
#include "FEditorWidgets.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "../../Render/RenderingThread.h"
#include "../DeveloperSettingsPanel.h"
#include "../TickableEditorObject.h"

#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include <GL/glew.h>
#else
#define GLFW_INCLUDE_NONE
#endif
#define GLFW_DLL
#include <GLFW/glfw3.h>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_glfw.h"
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include "imgui_impl_opengl3.h"
#endif
#include "ImGuizmo.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include "UMesh.h"
#include "UMaterial.h"
#include "UMeshComponent.h"
#include "../../Mesh/ULandscapeComponent.h"
#include "AActor.h"
#include "../../World/APostProcessVolume.h"
#include "ACamera.h"
#include "UScene.h"
#include "URay.h"
#include "UPrimitiveComponent.h"
#include "USphereComponent.h"
#include "UBoxComponent.h"
#include "UPhysicsWorld.h"
#include "ALight.h"
#include "PointLightComponent.h"
#include "UDirectionalLightComponent.h"
#include "EnvironmentLightComponent.h"
#include "LightComponent.h"
#include "FWorldSerializer.h"
#include "UObjImporter.h"
#include "UFbxImporter.h"
#include "FFileDialog.h"
#include "FEditorAssetWorkflow.h"
#include "FProcess.h"
#include "FIniFile.h"
#include "FRenderQualitySettings.h"
#include "FRenderQualityCVars.h"
#include "FConsoleManager.h"
#include "../../Script/UScriptComponent.h"
#include "../../Script/UScriptSubsystem.h"

#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cmath>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <cstring>
#include <functional>
#include <set>
#include <unordered_set>
#include <unordered_map>
#include "stb_image.h"          // declaration only; impl lives in USkyHDRI.cpp
namespace { int gEditorViewportShading = 2; }
int EditorViewportShading() { return gEditorViewportShading; }
void SetEditorViewportShading(int value) {
    gEditorViewportShading = SanitizeShadingModel(value);
    std::error_code ec; std::filesystem::create_directories("Config",ec);
    if (ec) return;
    const char* path="Config/EditorSettings.ini";
    std::ifstream input(path);
    if (!input && (std::filesystem::exists(path,ec) || ec)) return;
    std::vector<std::string> lines; std::string line;
    while (std::getline(input,line)) { if (!line.empty() && line.back()=='\r') line.pop_back(); lines.push_back(line); }
    if (input.bad()) return;
    auto normalize=[](std::string text) {
        const auto comment=text.find('#'); if(comment!=std::string::npos) text.erase(comment);
        const auto begin=text.find_first_not_of(" \t\r\n"); if(begin==std::string::npos) return std::string();
        const auto end=text.find_last_not_of(" \t\r\n"); text=text.substr(begin,end-begin+1);
        std::transform(text.begin(),text.end(),text.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        return text;
    };
    bool viewport=false, foundSection=false, foundKey=false; std::size_t insertAt=lines.size();
    for(std::size_t i=0;i<lines.size();++i) {
        const std::string text=normalize(lines[i]);
        if(text.size()>=2 && text.front()=='[' && text.back()==']') {
            viewport=normalize(text.substr(1,text.size()-2))=="viewport";
            if(viewport) { foundSection=true; insertAt=i+1; }
        } else if(viewport) {
            const auto eq=text.find('=');
            if(eq!=std::string::npos && normalize(text.substr(0,eq))=="shadingmodel") {
                lines[i]="ShadingModel = "+std::to_string(gEditorViewportShading); foundKey=true;
            }
        }
    }
    if(!foundKey) {
        if(!foundSection) { lines.push_back("[Viewport]"); insertAt=lines.size(); }
        lines.insert(lines.begin()+insertAt,"ShadingModel = "+std::to_string(gEditorViewportShading));
    }
    std::ofstream output(path,std::ios::trunc);
    if(output) for(const auto& entry:lines) output << entry << '\n';
}
void LoadEditorViewportShading() {
    gEditorViewportShading=2;
    FIniFile ini; if (ini.LoadFromFile("Config/EditorSettings.ini"))
        gEditorViewportShading=SanitizeShadingModel(ini.GetInt("Viewport","ShadingModel",2));
}
namespace {
ImGuiTextFilter gDetailsFilter;
bool gFilteringDetails = false;
int gCurrentScriptIndex = -1;
std::unordered_set<const AActor*> gHiddenActors;
const UWorld* gHiddenWorld = nullptr;
bool MatchesDetail(const char* label) { return !gFilteringDetails || gDetailsFilter.PassFilter(label); }
std::string FormatCount(size_t value) {
    std::string digits=std::to_string(value);
    for (int pos=static_cast<int>(digits.size())-3; pos>0; pos-=3) digits.insert(static_cast<size_t>(pos),1,',');
    return digits;
}
const char* ActorKind(const AActor* actor) {
    if (const auto* light = dynamic_cast<const ALight*>(actor)) {
        if (dynamic_cast<const UDirectionalLightComponent*>(light->lightComp)) return "Directional Light";
        return dynamic_cast<const EnvironmentLightComponent*>(light->lightComp) ? "Environment Light" : "Point Light";
    }
    return actor->mesh ? "Static Mesh" : "Actor";
}
const char* ActorGlyph(const AActor* actor) {
    if (dynamic_cast<const ALight*>(actor)) return dynamic_cast<const EnvironmentLightComponent*>(static_cast<const ALight*>(actor)->lightComp) ? u8"\ue178" : u8"\ue1c2";
    return actor->mesh ? u8"\ue061" : u8"\ue1db";
}
ImVec4 ActorIconColor(const AActor* actor) {
    if (const auto* light=dynamic_cast<const ALight*>(actor))
        return dynamic_cast<const EnvironmentLightComponent*>(light->lightComp) ? ImVec4(.95f,.76f,.31f,1) : ImVec4(.95f,.82f,.48f,1);
    return actor->mesh ? ImVec4(.56f,.76f,1,1) : ImVec4(.79f,.63f,1,1);
}
ImU32 AssetColor(const std::string& type) {
    if(type == "World") return IM_COL32(91,180,80,255); if(type == "Mesh") return IM_COL32(61,139,255,255);
    if(type == "Material") return IM_COL32(232,149,74,255); if(type == "Texture") return IM_COL32(217,73,61,255);
    if(type == "Script") return IM_COL32(167,123,240,255); if(type == "HDRI") return IM_COL32(242,193,78,255);
    return IM_COL32(140,140,140,255);
}
const char* AssetGlyph(const std::string& type) {
    if(type == "World") return u8"\ue231"; if(type == "Mesh") return u8"\ue061";
    if(type == "Material") return u8"\ue1dd"; if(type == "Texture") return u8"\ue0f6";
    if(type == "Script") return u8"\ue0c3"; if(type == "HDRI") return u8"\ue178";
    return u8"\ue0d7";
}
}
void EditorEngine::DrawMenuBar()
{
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 7));
    if (!ImGui::BeginMainMenuBar()) { ImGui::PopStyleVar(); return; }
    if (ImGui::BeginMenu("File"))
    {
        if (!fileMenuOpen_) {
            menuPlayTarget_ = {};
            try { menuPlayTarget_ = ResolvePlayTarget(FProcess::ExecutablePathWide()); }
            catch (const std::exception& error) { cbStatus_ = std::string("Could not locate project: ") + error.what(); }
            catch (...) { cbStatus_ = "Could not locate project."; }
        }
        fileMenuOpen_ = true;
        const auto& codeTarget = menuPlayTarget_;
        const bool visualStudioDiscoveryComplete = codeTarget.buildFirst && StartVisualStudioDiscovery();
        if (ImGui::MenuItem("New World", nullptr, false, !playing_ && !reloadDeferred_ && !pendingPlayBuild_)) RequestWorldAction(EWorldRequest::New);
        if (ImGui::MenuItem("New C++ Class...", nullptr, false, codeTarget.buildFirst && !playing_ && !reloadDeferred_ && !pendingPlayBuild_)) newCppClassRequested_=true;
        if (!codeTarget.buildFirst) ImGui::TextDisabled("C++ class creation requires a generated project solution.");
        if (ImGui::MenuItem("Save World", "Ctrl+S")) SaveWorld();
        if (ImGui::MenuItem("Save World As...", "Ctrl+Shift+S")) BeginWorldPathDialog(false);
        if (ImGui::MenuItem("Find World...", "Ctrl+O", false, CanReplaceWorld())) worldPickerRequested_=true;
        std::filesystem::path recentChoice;
        if (ImGui::BeginMenu("Recent Worlds", CanReplaceWorld())) {
            if (!recentMenuOpen_) {
                const auto count=recentWorlds_.size();
                recentWorlds_.erase(std::remove_if(recentWorlds_.begin(),recentWorlds_.end(),[&](const std::string& name) { std::string error; return !ValidateEditorStartupWorld(contentDir_,name,error); }),recentWorlds_.end());
                if (recentWorlds_.size()!=count) SaveRecentWorlds();
            }
            recentMenuOpen_=true;
            for (const auto& name : recentWorlds_) {
                if (ImGui::MenuItem(name.c_str())) {
                    const auto file=std::filesystem::absolute(std::filesystem::u8path(contentDir_)) / std::filesystem::u8path(name + ".world");
                    recentChoice=file;
                }
            }
            if (recentWorlds_.empty()) ImGui::TextDisabled("(no recent worlds)");
            ImGui::EndMenu();
        }
        else recentMenuOpen_=false;
        if (!recentChoice.empty()) RequestWorldAction(EWorldRequest::Open,recentChoice);
        if (ImGui::BeginMenu("Open World", !playing_ && !reloadDeferred_ && !pendingPlayBuild_))
        {
            bool any = false;
            for (const FEditorContentAsset& e : content_)
                if (e.category == "World")
                { const std::string label = e.relativePath.generic_u8string();
                  any = true; if (ImGui::MenuItem(label.c_str())) RequestWorldAction(EWorldRequest::Open, ResolveEditorContentPath(contentDir_, e)); }
            if (!any) ImGui::TextDisabled("(no .world in Content/)");
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Open in Visual Studio", nullptr, false, codeTarget.buildFirst && visualStudioDiscoveryComplete)) {
            try {
            const FClassInfo* info = nullptr;
            if (editorWorld_ && selected_ >= 0 && selected_ < static_cast<int>(editorWorld_->GetScene().Actors.size())) {
                const auto* actor = editorWorld_->GetScene().Actors[selected_];
                if (actor) for (const auto& entry : FActorFactory::EntriesOwnedBy(gameModule_ ? gameModule_->Owner() : nullptr))
                    if (entry.typeName == actor->TypeName()) { info = FindClassInfo(entry.typeName, EClassKind::Actor); break; }
            }
            std::filesystem::path source;
            if (info && info->sourceFile) source = std::filesystem::path(info->sourceFile);
            OpenInVisualStudio(codeTarget.solutionPath, source.empty() ? nullptr : &source, cbStatus_);
            } catch (const std::exception& error) { cbStatus_ = std::string("Could not open Visual Studio: ") + error.what(); }
              catch (...) { cbStatus_ = "Could not open Visual Studio."; }
        }
        if (ImGui::MenuItem("Project Settings...")) showProjectSettings_ = true;
        if (ImGui::MenuItem("Developer Settings...")) showDeveloperSettings_ = true;
        ImGui::Separator();
        if (ImGui::MenuItem("Quit")) RequestWorldAction(EWorldRequest::Quit);
        ImGui::EndMenu();
    }
    else { fileMenuOpen_ = false; recentMenuOpen_=false; }
    if (ImGui::BeginMenu("Edit"))
    {
        const bool canEdit = !playing_ && !reloadDeferred_ && !pendingPlayBuild_ && !landscapeDrag_ && !gizmoWasUsing_ && !flying_;
        if (ImGui::MenuItem("Cut", "Ctrl+X", false, canEdit && selected_ >= 0)) { clipboard_.clear(); CopySelected(); if (!clipboard_.empty()) DeleteSelected(); }
        if (ImGui::MenuItem("Copy", "Ctrl+C", false, canEdit && selected_ >= 0)) CopySelected();
        if (ImGui::MenuItem("Paste", "Ctrl+V", false, canEdit && !clipboard_.empty())) PasteClipboard();
        if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, canEdit && selected_ >= 0)) DuplicateSelected();
        if (ImGui::MenuItem("Delete", "Del", false, canEdit && selected_ >= 0)) DeleteSelected();
        ImGui::Separator();
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !playing_ && !reloadDeferred_ && !pendingPlayBuild_ && !undoStack_.empty())) Undo();
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !playing_ && !reloadDeferred_ && !pendingPlayBuild_ && !redoStack_.empty())) Redo();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Grid", nullptr, &showViewportGrid_);
        ImGui::MenuItem("Light icons", nullptr, &showViewportLights_);
        ImGui::MenuItem("Colliders", nullptr, &showViewportColliders_);
        ImGui::MenuItem("Statistics", nullptr, &showViewportStats_);
        ImGui::MenuItem("Depth View", nullptr, &depthView_);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Window"))
    {
        ImGui::MenuItem("World Outliner", nullptr, &showOutliner_);
        ImGui::MenuItem("Details", nullptr, &showDetails_);
        ImGui::MenuItem("Content Browser", nullptr, &showContentBrowser_);
        ImGui::MenuItem("Viewport", nullptr, &showViewport_);
        ImGui::Separator();
        ImGui::MenuItem("Build Log", nullptr, &showBuildLog_);
        ImGui::MenuItem("Output Log", nullptr, &showOutputLog_);
        if (ImGui::MenuItem("Demo HUD (PIE)", nullptr, demoHUDEnabled_)) SetDemoHUD(!demoHUDEnabled_);
        ImGui::MenuItem("Render Settings", nullptr, &showRenderSettings_);
        ImGui::MenuItem("Developer Settings", nullptr, &showDeveloperSettings_);
        ImGui::MenuItem("ImGui Demo", nullptr, &showDemo_);
        if (ImGui::MenuItem("Reset Layout")) { resetLayout_ = true; showBuildLog_ = true; }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Build"))
    {
        if (!buildMenuOpen_) {
            buildMenuTarget_ = {};
            try { buildMenuTarget_=ResolvePlayTarget(FProcess::ExecutablePathWide()); }
            catch (const std::exception& e) { cbStatus_=std::string("Could not locate build target: ")+e.what(); }
        }
        buildMenuOpen_=true;
        if (ImGui::MenuItem("Build Engine", nullptr, false, !buildMgr_.IsRunning() && !pendingPlayLaunch_))
            BuildEngine();
        const bool projectAvailable = buildMenuTarget_.buildFirst && !playing_ && !buildMgr_.IsRunning() && !pendingPlayLaunch_ && !pendingPlayBuild_;
        if (ImGui::MenuItem("Build Game Module", nullptr, false, projectAvailable)) BuildProject(false);
        if (ImGui::MenuItem("Build Standalone", nullptr, false, projectAvailable)) BuildProject(true);
        if (!projectAvailable) ImGui::TextDisabled("Project build unavailable while playing/building or without a generated solution.");
        ImGui::TextDisabled("Restart the editor to apply engine changes");
        if (ImGui::MenuItem("Build Log", nullptr, showBuildLog_)) showBuildLog_ = !showBuildLog_;
        ImGui::EndMenu();
    }
    else buildMenuOpen_=false;

    bool openAbout = false;
    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("Keyboard Shortcuts")) showKeyboardShortcuts_=true;
        if (ImGui::MenuItem("Lua Scripting Documentation")) OpenWithShell(ResolveEditorEngineRoot(FProcess::ExecutablePathWide().parent_path().parent_path())/"docs/scripting/lua-actor-scripting.md",cbStatus_);
        if (ImGui::MenuItem("Game Module Documentation")) OpenWithShell(ResolveEditorEngineRoot(FProcess::ExecutablePathWide().parent_path().parent_path())/"docs/scripting/game-module-debugging.md",cbStatus_);
        ImGui::Separator();
        openAbout = ImGui::MenuItem("About");
        ImGui::EndMenu();
    }
    if (openAbout) ImGui::OpenPopup("About Engine");
    if (ImGui::BeginPopupModal("About Engine", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("My First Game Engine | Dear ImGui 1.91.5 docking");
        ImGui::TextUnformatted("Third party: Dear ImGui (MIT), Inter (OFL), Lucide (ISC)");
        if (ImGui::Button("Close")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    const std::string title = worldName_ + "   " + contentDir_ + "/" + worldName_ + ".world";
    ImGui::SameLine((ImGui::GetWindowWidth() - ImGui::CalcTextSize(title.c_str()).x) * .5f);
    ImGui::TextDisabled("%s", title.c_str());
    if (revision_ != savedRevision_) { ImGui::SameLine(ImGui::GetWindowWidth() - 120); ImGui::TextDisabled("Unsaved changes"); }
    ImGui::EndMainMenuBar();
    ImGui::PopStyleVar();
}

void EditorEngine::DrawToolbar()
{
    auto icon = [](const char* label, const char* tip, bool enabled = true) {
        ImGui::BeginDisabled(!enabled);
        const bool clicked = ImGui::Button(label, ImVec2(28, 28));
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip);
        return clicked;
    };
    if (icon(u8"\ue14d", "Save", !playing_)) SaveWorld();
    ImGui::SameLine(); if (icon(u8"\ue2a1", "Undo", !playing_ && !undoStack_.empty())) Undo();
    ImGui::SameLine(); if (icon(u8"\ue2a0", "Redo", !playing_ && !redoStack_.empty())) Redo();
    ImGui::SameLine(); ImGui::BeginDisabled(playing_);
    if (ImGui::Button("+ Add Actor", ImVec2(0,28))) ImGui::OpenPopup("ToolbarAddActor");
    const ImVec2 addMenuPos(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y);
    if (ImGui::IsPopupOpen("ToolbarAddActor")) ImGui::SetNextWindowPos(addMenuPos);
    if (ImGui::BeginPopup("ToolbarAddActor")) {
        if (ImGui::MenuItem("Empty Actor")) AddActor("Empty", "Actor");
        if (ImGui::MenuItem("Cube")) AddActor("Cube", "Cube");
        if (ImGui::MenuItem("Sphere")) AddActor("Sphere", "Sphere");
        if (ImGui::MenuItem("Plane")) AddActor("Plane", "Plane");
        if (ImGui::MenuItem("Landscape")) AddActor("Landscape", "Landscape");
        if (ImGui::MenuItem("Directional Light")) AddActor("DirectionalLight", "DirectionalLight");
        if (ImGui::MenuItem("Point Light")) AddActor("Light", "PointLight");
        if (ImGui::MenuItem("Env Light")) AddActor("EnvLight", "EnvLight");
        if (ImGui::MenuItem("Post Process Volume")) AddActor("PostProcessVolume", "PostProcessVolume");
        ImGui::Separator(); ImGui::TextDisabled("Game");
        const auto gameActors = FActorFactory::EntriesOwnedBy(gameModule_ ? gameModule_->Owner() : nullptr);
        if (gameActors.empty()) ImGui::TextDisabled("(no game classes)");
        ImGui::PushID("Game");
        for (const auto& entry : gameActors)
            if (ImGui::MenuItem(entry.displayName.c_str())) AddGameActor(entry.typeName);
        ImGui::PopID();
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();
    const char* gizmos[] = { u8"\ue121", u8"\ue149", u8"\ue2ec" };
    const char* tips[] = { "Move (W)", "Rotate (E)", "Scale (R)" };
    for (int i=0; i<3; ++i) {
        ImGui::SameLine();
        const bool active = gizmoOp_ == i;
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.24f,.55f,1,1));
        if (icon(gizmos[i], tips[i], !playing_)) gizmoOp_ = i;
        if (active) ImGui::PopStyleColor();
    }
    ImGui::SameLine(); ImGui::Checkbox("Local", &gizmoLocal_);
    ImGui::SameLine(std::max(ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetScrollX() + ImGui::GetStyle().ItemSpacing.x, ImGui::GetWindowWidth() * .36f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.18f,.49f,.20f,1));
    ImGui::BeginDisabled(playing_ || reloadDeferred_ || pendingPlayBuild_ || pendingPlayLaunch_ || buildMgr_.IsRunning());
    if (ImGui::Button(pendingPlayBuild_ ? u8"Building\u2026" : "Play", ImVec2(pendingPlayBuild_ ? 85 : 55,28))) OnPlay();
    ImGui::EndDisabled();
    ImGui::PopStyleColor();
    ImGui::SameLine();
    const bool paused = playing_ && pieWorld_ && pieWorld_->IsPaused();
    if (paused) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.24f,.55f,1,1));
    if (icon(u8"\ue12e", paused ? "Resume" : "Pause", playing_ && pieWorld_)) pieWorld_->SetPaused(!pieWorld_->IsPaused());
    if (paused) ImGui::PopStyleColor();
    ImGui::SameLine(); if (icon(u8"\ue146", "Step one frame (F10)", paused)) pieWorld_->RequestSingleStep();
    ImGui::SameLine(); if (icon(u8"\ue167", "Stop", playing_)) OnStop();
    if (playing_) { ImGui::SameLine(); ImGui::TextDisabled("%s", paused ? "Paused" : "Playing"); }
    ImGui::SameLine();
    if (pendingPlayLaunch_) { ImGui::BeginDisabled(); ImGui::Button("Building...", ImVec2(85,28)); ImGui::EndDisabled(); }
    else if (icon(u8"\ue426", "Play in Window", !playing_ && !pendingPlayBuild_ && !buildMgr_.IsRunning())) LaunchGameProcess();
    auto& worldOverrides = editorWorld_->GetScene().renderOverrides;
    ImGui::SameLine(); ImGui::TextDisabled(worldOverrides.shadingModel ? "Shading *" : "Shading");
    if(worldOverrides.shadingModel && ImGui::IsItemHovered()) ImGui::SetTooltip("World shading override is active");
    int sm = EditorViewportShading();
    FRenderQuality toolbarProfile = FRenderQualityCVars::Read("Editor");
    const char* models[] = { "Flat", "Gouraud", "Phong", "PBR" };
    for (int i=0; i<IM_ARRAYSIZE(models); ++i) {
        ImGui::SameLine(0, 0);
        const bool selected = sm == i;
        if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.24f,.55f,1,1));
        if (ImGui::Button(models[i], ImVec2(0,28))) { sm = i; SetEditorViewportShading(i); }
        if (selected) ImGui::PopStyleColor();
    }
    FRenderFeatures features = toolbarProfile.features;
    features.shadows = worldOverrides.shadows.value_or(features.shadows);
    features.rayTracing = worldOverrides.rayTracing.value_or(features.rayTracing);
    features.rayTracedShadows = worldOverrides.rayTracedShadows.value_or(features.rayTracedShadows);
    features.rayTracedGI = worldOverrides.rayTracedGI.value_or(features.rayTracedGI);
    features.rayTracedReflections = worldOverrides.rayTracedReflections.value_or(features.rayTracedReflections);
    features.rayTracedTranslucency = worldOverrides.rayTracedTranslucency.value_or(features.rayTracedTranslucency);
    auto editBool = [&](const char* label, bool& value, std::optional<bool>& overrideValue, bool& profileValue) {
        bool edited=value;
        ImGui::BeginDisabled(playing_ && overrideValue.has_value());
        const bool changed=ImGui::Checkbox(label,&edited);
        ImGui::EndDisabled();
        if(changed) {
            if(overrideValue) { PushUndo(); overrideValue=edited; }
            else { profileValue=edited; FRenderQualityCVars::Write("Editor",toolbarProfile); SaveRenderSettings(); }
            value=edited;
        }
        if(overrideValue && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(playing_ ? "World override locked during PIE" : "World override active");
    };
    ImGui::SameLine(); editBool(worldOverrides.shadows ? "Shadows *" : "Shadows",features.shadows,worldOverrides.shadows,toolbarProfile.features.shadows);
    ImGui::SameLine();
    const bool rtOverride = worldOverrides.rayTracing.has_value() || worldOverrides.rayTracedShadows.has_value() ||
        worldOverrides.rayTracedGI.has_value() || worldOverrides.rayTracedReflections.has_value() ||
        worldOverrides.rayTracedTranslucency.has_value();
    char rtLabel[80]; std::snprintf(rtLabel, sizeof(rtLabel), "Ray Tracing%s \xc2\xb7 %s", rtOverride ? " *" : "", features.rayTracing ? "On" : "Off");
    const int effectiveShading=worldOverrides.shadingModel.value_or(sm);
    ImGui::BeginDisabled(effectiveShading < 2);
    if (ImGui::Button(rtLabel, ImVec2(0,28))) ImGui::OpenPopup("RayTracingMenu");
    const ImVec2 rtMenuPos(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y);
    ImGui::EndDisabled();
    if (effectiveShading < 2 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Ray tracing is unavailable in Flat and Gouraud shading");
    else if (rtOverride && ImGui::IsItemHovered()) ImGui::SetTooltip("World override active");
    if (ImGui::IsPopupOpen("RayTracingMenu")) ImGui::SetNextWindowPos(rtMenuPos);
    if (ImGui::BeginPopup("RayTracingMenu")) {
        ImGui::TextDisabled("RASTERIZATION");
        bool raster = true; ImGui::BeginDisabled(); ImGui::Checkbox("Hardware Raster (always on)", &raster); ImGui::EndDisabled();
        ImGui::Separator(); ImGui::TextDisabled("RAY TRACING");
        ImGui::BeginDisabled(effectiveShading < 2);
        editBool("Enable Ray Tracing",features.rayTracing,worldOverrides.rayTracing,toolbarProfile.features.rayTracing);
        ImGui::BeginDisabled(!features.rayTracing);
        ImGui::Indent(); editBool("Shadows",features.rayTracedShadows,worldOverrides.rayTracedShadows,toolbarProfile.features.rayTracedShadows);
        editBool("Global Illumination",features.rayTracedGI,worldOverrides.rayTracedGI,toolbarProfile.features.rayTracedGI);
        editBool("Reflections",features.rayTracedReflections,worldOverrides.rayTracedReflections,toolbarProfile.features.rayTracedReflections);
        editBool("Ray-Traced Translucency",features.rayTracedTranslucency,worldOverrides.rayTracedTranslucency,toolbarProfile.features.rayTracedTranslucency); ImGui::Unindent();
        ImGui::TextDisabled("Ray backend: %s", RayBackendName(RayTracingBackendSelection().selected));
        ImGui::EndDisabled(); ImGui::EndDisabled();
        ImGui::Separator(); if (ImGui::MenuItem("Render Settings...")) showRenderSettings_ = true;
        ImGui::EndPopup();
    }
    ImGui::SameLine(); if (icon(u8"\ue154", "Render Settings")) showRenderSettings_ = true;
}

bool FEditorOutliner::IsActorHidden(const AActor* actor) { return gHiddenActors.count(actor) != 0; }
void FEditorOutliner::RestoreHidden(UWorld* world, const std::vector<std::string>& names, const std::vector<int>& indices) {
    gHiddenActors.clear(); gHiddenWorld = world;
    if (!world) return;
    const auto& actors = world->GetScene().Actors;
    for (size_t n=0; n<names.size(); ++n) {
        if (n<indices.size() && indices[n]>=0 && static_cast<size_t>(indices[n])<actors.size() && actors[indices[n]]->name==names[n]) {
            gHiddenActors.insert(actors[indices[n]]); continue;
        }
        for (auto* actor : actors) if (actor && actor->name==names[n] && !gHiddenActors.count(actor)) { gHiddenActors.insert(actor); break; }
    }
}

void EditorEngine::DrawOutliner()
{
    auto& world = ActiveWorld();
    auto& actors = world.GetScene().Actors;
    if (gHiddenWorld != editorWorld_) { gHiddenWorld = editorWorld_; gHiddenActors.clear(); }
    if (!playing_) for (auto it = gHiddenActors.begin(); it != gHiddenActors.end(); ) {
        if (std::find(actors.begin(), actors.end(), *it) == actors.end()) it = gHiddenActors.erase(it); else ++it;
    }
    static ImGuiTextFilter filter;
    ImGui::SetNextItemWidth(std::max(60.0f, ImGui::GetContentRegionAvail().x - 108.0f));
    if(ImGui::InputTextWithHint("##actorSearch",u8"\ue151 Search actors...",filter.InputBuf,IM_ARRAYSIZE(filter.InputBuf))) filter.Build();
    ImGui::SameLine(); ImGui::BeginDisabled(playing_);
    if (ImGui::SmallButton(u8"\ue13d Add")) ImGui::OpenPopup("AddActorMenu");
    if (ImGui::BeginPopup("AddActorMenu")) {
        if (ImGui::MenuItem("Empty Actor")) AddActor("Empty", "Actor");
        if (ImGui::MenuItem("Cube")) AddActor("Cube", "Cube");
        if (ImGui::MenuItem("Sphere")) AddActor("Sphere", "Sphere");
        if (ImGui::MenuItem("Plane")) AddActor("Plane", "Plane");
        if (ImGui::MenuItem("Landscape")) AddActor("Landscape", "Landscape");
        if (ImGui::MenuItem("Directional Light")) AddActor("DirectionalLight", "DirectionalLight");
        if (ImGui::MenuItem("Point Light")) AddActor("Light", "PointLight");
        if (ImGui::MenuItem("Env Light")) AddActor("EnvLight", "EnvLight");
        if (ImGui::MenuItem("Post Process Volume")) AddActor("PostProcessVolume", "PostProcessVolume");
        ImGui::Separator(); ImGui::TextDisabled("Game");
        const auto gameActors = FActorFactory::EntriesOwnedBy(gameModule_ ? gameModule_->Owner() : nullptr);
        if (gameActors.empty()) ImGui::TextDisabled("(no game classes)");
        ImGui::PushID("Game");
        for (const auto& entry : gameActors)
            if (ImGui::MenuItem(entry.displayName.c_str())) AddGameActor(entry.typeName);
        ImGui::PopID();
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(); if (ImGui::SmallButton(u8"\ue0dc")) ImGui::OpenPopup("ActorTypeFilter");
    static bool showMesh=true, showLight=true, showActor=true;
    if (ImGui::BeginPopup("ActorTypeFilter")) { ImGui::Checkbox("Mesh", &showMesh); ImGui::Checkbox("Light", &showLight); ImGui::Checkbox("Actor", &showActor); ImGui::EndPopup(); }
    auto indexOf = [&](AActor* a) -> int { for (int i=0;i<(int)actors.size();++i) if(actors[i]==a) return i; return -1; };
    auto children = [&](AActor* a) { std::vector<AActor*> result; for(AActor* other:actors) if(other && other!=a && other->RootComponent && other->RootComponent->attachParent && other->RootComponent->attachParent->GetOwner()==a) result.push_back(other); return result; };
    std::function<bool(AActor*)> visible = [&](AActor* actor) {
        const int idx=indexOf(actor); if(idx<0) return false;
        const bool kind=dynamic_cast<ALight*>(actor) ? showLight : actor->mesh ? showMesh : showActor;
        const std::string& name = playing_ ? actor->name : actorNames_[idx];
        if(kind && (filter.PassFilter(name.c_str()) || filter.PassFilter(ActorKind(actor)))) return true;
        for(AActor* child:children(actor)) if(visible(child)) return true;
        return false;
    };
    int toDelete=-1; bool toDuplicate=false, toCut=false, toCopy=false, toPaste=false; AActor* reparentChild=nullptr; AActor* reparentParent=nullptr; bool doReparent=false;
    auto resolvePayload = [&](const ImGuiPayload* payload) -> AActor* {
        if (!payload || payload->DataSize <= 0) return nullptr;
        const std::string data(static_cast<const char*>(payload->Data), payload->DataSize);
        const auto separator = data.find('\n');
        if (separator == std::string::npos) return nullptr;
        char* end = nullptr;
        const long index = std::strtol(data.c_str(), &end, 10);
        if (end != data.c_str() + separator || index < 0 || static_cast<size_t>(index) >= actors.size()) return nullptr;
        AActor* candidate = actors[static_cast<size_t>(index)];
        return candidate && candidate->name == data.substr(separator + 1) ? candidate : nullptr;
    };
    const float footer=ImGui::GetTextLineHeightWithSpacing()+4;
    ImGui::BeginChild("##actorTree", ImVec2(0,-footer), false);
    if (ImGui::BeginTable("##actors", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthStretch, .62f);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, .38f);
        ImGui::TableHeadersRow();
        std::function<void(AActor*)> drawNode = [&](AActor* actor) {
            const int idx=indexOf(actor); if(idx<0 || !visible(actor)) return;
            auto kids=children(actor); bool hasVisible=false; for(AActor* child:kids) hasVisible |= visible(child);
            ImGui::PushID(actor); ImGui::TableNextRow(ImGuiTableRowFlags_None,24.0f); ImGui::TableSetColumnIndex(0);
            const bool hidden=gHiddenActors.count(actor)!=0;
            if(hidden) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha*.45f);
            ImGuiTreeNodeFlags flags=ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAllColumns | ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_DefaultOpen;
            if(selected_==idx) flags |= ImGuiTreeNodeFlags_Selected;
            if(!hasVisible) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
            const std::string label="        "+(playing_ ? actor->name : actorNames_[idx])+"###actor";
            const float labelRight=ImGui::GetCursorScreenPos().x+ImGui::GetContentRegionAvail().x;
            ImGui::PushStyleColor(ImGuiCol_Header,ImVec4(.173f,.353f,.620f,1));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered,ImVec4(.165f,.165f,.165f,1));
            ImGui::PushStyleColor(ImGuiCol_HeaderActive,ImVec4(.173f,.353f,.620f,1));
            if(selected_==idx) ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.812f,.878f,1,1));
            const bool open=ImGui::TreeNodeEx(label.c_str(),flags);
            if(selected_==idx) ImGui::PopStyleColor();
            ImGui::PopStyleColor(3);
            const ImVec2 rowMin=ImGui::GetItemRectMin();
            if (stressAutoDrop_ && stressDone_ == 1) {
                if (actor->name == stressActorName_) { stressSourceX_ = rowMin.x + 80.f; stressSourceY_ = rowMin.y + 10.f; }
                else if (actor->name == "Sphere") { stressTargetX_ = rowMin.x + 80.f; stressTargetY_ = rowMin.y + 10.f; }
            }
            ImGui::GetWindowDrawList()->AddText(ImVec2(rowMin.x+ImGui::GetTreeNodeToLabelSpacing(),rowMin.y+ImGui::GetStyle().FramePadding.y),ImGui::GetColorU32(ActorIconColor(actor)),ActorGlyph(actor));
            if(ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen() && ImGui::GetIO().MousePos.x<labelRight) SetSelection(idx);
            if(ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) FocusActor(idx);
            if (actorRenameActor_ == actor) {
                if (actorRenameFocus_) { ImGui::SetKeyboardFocusHere(); actorRenameFocus_ = false; }
                ImGui::SetNextItemWidth(-1);
                if (ImGui::InputText("##ActorRename", cbBuf_, sizeof(cbBuf_), ImGuiInputTextFlags_EnterReturnsTrue)) {
                    if (*cbBuf_ && actor->name != cbBuf_ && TryPushUndo()) { actorNames_[idx] = cbBuf_; actor->name = cbBuf_; }
                    actorRenameActor_ = nullptr;
                } else if (ImGui::IsItemDeactivated()) actorRenameActor_ = nullptr;
            }
            if(!playing_ && ImGui::BeginDragDropSource()) { const std::string payload=std::to_string(idx)+"\n"+actor->name; ImGui::SetDragDropPayload("OUTLINER_ACTOR",payload.data(),payload.size()); ImGui::TextUnformatted(actorNames_[idx].c_str()); ImGui::EndDragDropSource(); }
            if(!playing_ && ImGui::BeginDragDropTarget()) { if(const ImGuiPayload* pl=ImGui::AcceptDragDropPayload("OUTLINER_ACTOR")) { reparentChild=resolvePayload(pl); reparentParent=actor; doReparent=true; } ImGui::EndDragDropTarget(); }
            if(!playing_ && ImGui::BeginPopupContextItem()) {
                SetSelection(idx); if(ImGui::IsWindowAppearing()) std::snprintf(cbBuf_,sizeof(cbBuf_),"%s",actorNames_[idx].c_str());
                if(ImGui::InputText("Name",cbBuf_,sizeof(cbBuf_),ImGuiInputTextFlags_EnterReturnsTrue)) { if (TryPushUndo()) { actorNames_[idx]=cbBuf_; actor->name=cbBuf_; } ImGui::CloseCurrentPopup(); }
                if(actor->RootComponent->attachParent && ImGui::MenuItem("Unparent")) { reparentChild=actor; reparentParent=nullptr; doReparent=true; }
                if(ImGui::MenuItem("Focus", "F")) FocusActor(idx);
                if(ImGui::MenuItem("Rename", "F2")) { actorRenameActor_=actor; actorRenameFocus_=true; std::snprintf(cbBuf_,sizeof(cbBuf_),"%s",actorNames_[idx].c_str()); }
                if(ImGui::MenuItem("Copy", "Ctrl+C")) toCopy=true;
                if(ImGui::MenuItem("Cut", "Ctrl+X")) toCut=true;
                if(ImGui::MenuItem("Paste", "Ctrl+V", false, !clipboard_.empty())) toPaste=true;
                if(ImGui::MenuItem("Duplicate", "Ctrl+D")) toDuplicate=true;
                if(ImGui::MenuItem("Delete", "Del")) toDelete=idx; ImGui::EndPopup();
            }
            if(hidden) ImGui::PopStyleVar();
            ImGui::TableSetColumnIndex(1);
            const ImVec2 cellStart=ImGui::GetCursorScreenPos();
            const float cellRight=cellStart.x+ImGui::GetContentRegionAvail().x;
            ImGui::PushClipRect(cellStart,ImVec2(cellRight-23.0f,cellStart.y+24.0f),true);
            ImGui::PushStyleColor(ImGuiCol_Text, selected_==idx ? ImVec4(.812f,.878f,1,1) : ImVec4(.478f,.478f,.478f,1));
            ImGui::TextUnformatted(ActorKind(actor)); ImGui::PopStyleColor(); ImGui::PopClipRect();
            ImGui::SameLine(); ImGui::SetCursorScreenPos(ImVec2(cellRight-22.0f,cellStart.y));
            ImGui::BeginDisabled(playing_);
            ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(0,0,0,0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered,ImVec4(0,0,0,0));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive,ImVec4(0,0,0,0));
            ImGui::PushStyleColor(ImGuiCol_Text, selected_==idx ? ImVec4(.812f,.878f,1,1) : ImVec4(.478f,.478f,.478f,1));
            if(ImGui::SmallButton(hidden ? u8"\ue0bb" : u8"\ue0ba")) { if(hidden) gHiddenActors.erase(actor); else gHiddenActors.insert(actor); }
            ImGui::PopStyleColor(4);
            ImGui::EndDisabled();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip(playing_ ? "Editor visibility is unavailable during play" : hidden ? "Show in editor" : "Hide in editor");
            if(open && hasVisible) { for(AActor* child:kids) drawNode(child); ImGui::TreePop(); }
            ImGui::PopID();
        };
        ImGui::TableNextRow(ImGuiTableRowFlags_None,24.0f); ImGui::TableSetColumnIndex(0);
        const std::string worldLabel=std::string(u8"\ue231 ")+worldName_+"###world";
        const bool worldOpen=ImGui::TreeNodeEx(worldLabel.c_str(),ImGuiTreeNodeFlags_DefaultOpen|ImGuiTreeNodeFlags_OpenOnArrow|ImGuiTreeNodeFlags_SpanAvailWidth);
        if(!playing_ && ImGui::BeginDragDropTarget()) { if(const ImGuiPayload* pl=ImGui::AcceptDragDropPayload("OUTLINER_ACTOR")) { reparentChild=resolvePayload(pl); reparentParent=nullptr; doReparent=true; } ImGui::EndDragDropTarget(); }
        ImGui::TableSetColumnIndex(1); ImGui::TextColored(ImVec4(.478f,.478f,.478f,1),"World");
        if(worldOpen) { for(AActor* actor:actors) if(actor && actor->RootComponent && !actor->RootComponent->attachParent) drawNode(actor); ImGui::TreePop(); }
        ImGui::EndTable();
    }
    ImGui::Dummy(ImVec2(-1,std::max(20.0f,ImGui::GetContentRegionAvail().y)));
    if(!playing_ && ImGui::BeginDragDropTarget()) { if(const ImGuiPayload* pl=ImGui::AcceptDragDropPayload("OUTLINER_ACTOR")) { reparentChild=resolvePayload(pl); reparentParent=nullptr; doReparent=true; } ImGui::EndDragDropTarget(); }
    ImGui::EndChild();
    ImGui::TextColored(ImVec4(.478f,.478f,.478f,1),"%s actors  \xc2\xb7  %d selected",FormatCount(actors.size()).c_str(),selected_>=0 && selected_<(int)actors.size()?1:0);
    if(doReparent && reparentChild) {
        auto* before = reparentChild->RootComponent->attachParent;
        SetActorParent(reparentChild,reparentParent);
        if (stressRequireInteractions_ && stressDone_ == 1 &&
            reparentChild->RootComponent->attachParent != before) {
            stressSawDrop_ = true;
            std::puts("[GameModule] stress observed Outliner drop");
        }
    }
    if(toDelete>=0) DeleteActorAt(toDelete);
    if(toCut) { clipboard_.clear(); CopySelected(); if (!clipboard_.empty()) DeleteSelected(); }
    if(toCopy) CopySelected();
    if(toPaste) PasteClipboard();
    if(toDuplicate) DuplicateSelected();
}

AActor* EditorEngine::DetailsActor()
{
    auto& actors = ActiveWorld().GetScene().Actors;
    if (!playing_ && detailsLocked_) {
        if (detailsLockedActor_ && std::find(actors.begin(), actors.end(), detailsLockedActor_) != actors.end()) return detailsLockedActor_;
        detailsLocked_=false; detailsLockedActor_=nullptr;
    }
    return selected_ >= 0 && selected_ < static_cast<int>(actors.size()) ? actors[selected_] : nullptr;
}

void EditorEngine::DrawDetails()
{
    AActor* a=DetailsActor();
    if(detailsDisplayedActor_!=a) { detailsDisplayedActor_=a; detailComp_=DetailActor; detailSelectedComponent_=nullptr; scriptValidation_.clear(); }
    if(!a) { detailsNameActor_=nullptr; detailsNameEditing_=false; ImGui::TextDisabled("Select an actor in the World Outliner."); return; }
    if (detailSelectedComponent_ && std::none_of(a->Components().begin(),a->Components().end(),[&](const auto& owned){return owned.get()==detailSelectedComponent_;})) {
        detailSelectedComponent_=nullptr; detailComp_=DetailActor;
    }
    if(detailsNameActor_!=a) { detailsNameActor_=a; detailsNameEditing_=false; }
    if(!detailsNameEditing_ && a->name != detailsNameBuffer_) std::snprintf(detailsNameBuffer_,sizeof(detailsNameBuffer_),"%s",a->name.c_str());
    const float lockWidth=ImGui::GetFrameHeight()+ImGui::GetStyle().ItemSpacing.x+4.0f;
    ImGui::SetNextItemWidth(std::max(1.0f,ImGui::GetContentRegionAvail().x-lockWidth));
    ImGui::BeginDisabled(playing_);
    if(ImGui::InputText("##actorName",detailsNameBuffer_,sizeof(detailsNameBuffer_),ImGuiInputTextFlags_EnterReturnsTrue)) {
        PushUndo(); a->name=detailsNameBuffer_; RebuildActorNames();
    }
    detailsNameEditing_=ImGui::IsItemActive();
    ImGui::EndDisabled(); ImGui::SameLine();
    ImGui::BeginDisabled(playing_);
    if(ImGui::SmallButton(detailsLocked_ ? u8"\ue10b" : u8"\ue10c")) { detailsLocked_=!detailsLocked_; detailsLockedActor_=detailsLocked_?a:nullptr; }
    ImGui::EndDisabled();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip(detailsLocked_ ? "Unlock selection" : "Lock selection");
    const std::string asset=a->mesh ? a->mesh->meshRef : std::string();
    ImGui::TextDisabled("%s%s%s",ActorKind(a),asset.empty()?"":"  \xc2\xb7  ",asset.c_str());
    if(playing_) ImGui::TextColored(ImVec4(.88f,.66f,.35f,1),"PIE read-only");
    ImGui::Separator();
    ImGui::TextDisabled("Components");
    const float addWidth=ImGui::CalcTextSize("+ Add Component").x+2.0f*ImGui::GetStyle().FramePadding.x;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(),ImGui::GetWindowContentRegionMax().x-addWidth));
    ImGui::BeginDisabled(playing_); DrawAddComponentDetails(*a); ImGui::EndDisabled();
    ImGui::BeginChild("##components",ImVec2(0,90),true);
    auto* light=dynamic_cast<ALight*>(a);
    UActorComponent* removeComponent = nullptr;
    std::unordered_set<USceneComponent*> drawnComponents;
    std::function<void(USceneComponent*)> drawComponent=[&](USceneComponent* component) {
        if(!component || component->GetOwner()!=a || !drawnComponents.insert(component).second) return;
        const bool isLight=light && component==light->lightComp;
        int ownedIndex=-1; for (size_t i=0;i<a->Components().size();++i) if (a->Components()[i].get()==component) { ownedIndex=static_cast<int>(i); break; }
        int kind=isLight?DetailLight:component==a->mesh?DetailMesh:component==a->physics?DetailCollision:component==a->RootComponent?DetailActor:DetailScriptBase+ownedIndex;
        bool children=false; for(USceneComponent* child:component->children) if(child && child->GetOwner()==a) { children=true; break; }
        ImGui::PushID(component);
        ImGuiTreeNodeFlags flags=ImGuiTreeNodeFlags_OpenOnArrow|ImGuiTreeNodeFlags_SpanAvailWidth|ImGuiTreeNodeFlags_DefaultOpen;
        if(detailComp_==kind) flags|=ImGuiTreeNodeFlags_Selected;
        if(!children) flags|=ImGuiTreeNodeFlags_Leaf|ImGuiTreeNodeFlags_NoTreePushOnOpen;
        const char* glyph=isLight ? (dynamic_cast<EnvironmentLightComponent*>(light->lightComp)?u8"\ue178":u8"\ue1c2") : component==a->mesh?u8"\ue061":component==a->physics?u8"\ue1cb":u8"\ue1db";
        const std::string label=std::string(glyph)+" "+(component->name.empty()?std::string(component->TypeName()):component->name)+(component==a->RootComponent?" (Root)":"");
        const bool open=ImGui::TreeNodeEx(label.c_str(),flags);
        if(ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) { detailComp_=kind; detailSelectedComponent_=component; }
        if (!playing_ && ImGui::BeginPopupContextItem()) {
            const bool removable=component->defaultSubobjectName.empty() && !isLight && (component!=a->RootComponent || component==a->mesh || component==a->physics);
            if (ImGui::MenuItem("Remove Component", nullptr, false, removable)) removeComponent=component;
            if (!removable && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Required and constructor-created components cannot be removed.");
            ImGui::EndPopup();
        }
        if(open && children) { for(USceneComponent* child:component->children) drawComponent(child); ImGui::TreePop(); }
        ImGui::PopID();
    };
    drawComponent(a->RootComponent);
    for (const auto& owned : a->Components()) if (auto* scene=dynamic_cast<USceneComponent*>(owned.get())) {
        if (drawnComponents.count(scene)) continue;
        auto* top=scene; while (top->attachParent && top->attachParent->GetOwner()==a) top=top->attachParent;
        drawComponent(top);
    }
    for(size_t i=0;i<a->Components().size();++i) {
        auto* component=a->Components()[i].get(); if(dynamic_cast<USceneComponent*>(component)) continue;
        auto* script=dynamic_cast<UScriptComponent*>(component);
        ImGui::PushID((int)i); const std::string label=std::string(u8"   \ue0c3 ")+(script ? (script->ScriptPath().empty()?"Unassigned":script->ScriptPath().filename().u8string()) : std::string(component->TypeName()));
        if(ImGui::Selectable(label.c_str(),detailComp_==DetailScriptBase+(int)i)) { detailComp_=DetailScriptBase+(int)i; detailSelectedComponent_=component; scriptValidation_.clear(); }
        if (!playing_ && ImGui::BeginPopupContextItem()) { const bool removable=component->defaultSubobjectName.empty(); if (ImGui::MenuItem("Remove Component",nullptr,false,removable)) removeComponent=component; if (!removable && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Constructor-created components cannot be removed."); ImGui::EndPopup(); }
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (removeComponent) RemoveEditorComponent(*a, removeComponent);
    UActorComponent* selectedComponent = detailSelectedComponent_;
    const bool canRemoveSelected=selectedComponent && selectedComponent->defaultSubobjectName.empty() &&
        (!light || selectedComponent != light->lightComp) &&
        (selectedComponent!=a->RootComponent || selectedComponent==a->mesh || selectedComponent==a->physics);
    ImGui::BeginDisabled(playing_ || !canRemoveSelected);
    if (ImGui::SmallButton("Remove Selected Component")) RemoveEditorComponent(*a, selectedComponent);
    ImGui::EndDisabled();
    if (selectedComponent && !canRemoveSelected && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Required and constructor-created components cannot be removed.");
    ImGui::SetNextItemWidth(-1);
    if(ImGui::InputTextWithHint("##propertySearch",u8"\ue151 Search properties...",gDetailsFilter.InputBuf,IM_ARRAYSIZE(gDetailsFilter.InputBuf))) gDetailsFilter.Build();
    gFilteringDetails=true;
    static bool transformOpen=true, physicsOpen=true, lightOpen=true;
    EditorWidgets::SectionHeader(u8"\ue1db Transform",a->RootComponent->attachParent?"local":"",&transformOpen);
    if(transformOpen) { ImGui::BeginDisabled(playing_); ImGui::PushID("actorTransform"); DrawActorTransformDetails(*a); ImGui::PopID(); ImGui::EndDisabled(); }
    if(a->mesh) { ImGui::PushID("mesh"); DrawMeshDetails(*a->mesh); ImGui::PopID(); if(shapePreviewTarget_) { detailComp_=DetailMesh; detailSelectedComponent_=a->mesh; } }
    if(a->physics) {
        const char* info=a->physics->bSimulate?"Simulating":a->physics->GetShape()==EShape::Sphere?"Sphere":"Box";
        EditorWidgets::SectionHeader(u8"\ue1cb Physics",info,&physicsOpen);
        if(physicsOpen) { ImGui::BeginDisabled(playing_); ImGui::PushID("physics"); DrawCollisionDetails(*a->physics); ImGui::PopID(); ImGui::EndDisabled(); }
    }
    if(light && light->lightComp) {
        EditorWidgets::SectionHeader(u8"\ue1c2 Light",dynamic_cast<EnvironmentLightComponent*>(light->lightComp)?"Environment":
            dynamic_cast<UDirectionalLightComponent*>(light->lightComp)?"Directional":"Point",&lightOpen);
        if(lightOpen) { ImGui::BeginDisabled(playing_); ImGui::PushID("light"); DrawLightDetails(*light); ImGui::PopID(); ImGui::EndDisabled(); }
    }
    for(size_t i=0;i<a->Components().size();++i) {
        auto* script=dynamic_cast<UScriptComponent*>(a->Components()[i].get()); if(!script) continue;
        ImGui::PushID((int)i); const std::string title=std::string(u8"\ue0c3 Script ")+std::to_string(i);
        const bool open=ImGui::CollapsingHeader(title.c_str(),ImGuiTreeNodeFlags_DefaultOpen);
        if(ImGui::IsItemClicked() && detailComp_!=DetailScriptBase+(int)i) { detailComp_=DetailScriptBase+(int)i; detailSelectedComponent_=script; scriptValidation_.clear(); }
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(),ImGui::GetWindowWidth()-65.0f));
        const bool error=detailComp_==DetailScriptBase+(int)i && !scriptValidation_.empty();
        if(error) ImGui::TextColored(ImVec4(.95f,.36f,.33f,1),"Error");
        else ImGui::TextDisabled("%s",script->IsEnabled()?"Enabled":"Disabled");
        const size_t count=a->Components().size();
        gCurrentScriptIndex=(int)i;
        if(open) { ImGui::BeginDisabled(playing_); DrawScriptDetails(*a,*script); ImGui::EndDisabled(); }
        gCurrentScriptIndex=-1;
        ImGui::PopID(); if(a->Components().size()!=count) break;
    }
    ImGui::BeginDisabled(playing_);
    if (auto* volume = dynamic_cast<APostProcessVolume*>(a)) {
        if (ImGui::CollapsingHeader("Post Process Volume", ImGuiTreeNodeFlags_DefaultOpen)) {
            glm::vec3 extents = volume->HalfExtents;
            bool changed = EDITOR_LOCKED_VALUES("Box Half Extents", &extents.x, 3, .1f, .01f, 10000.f);
            if (ImGui::IsItemActivated()) PushUndo();
            if (changed) volume->HalfExtents = glm::max(extents, glm::vec3(.01f));
            DrawPostProcessVolumeDetails(*volume);
        }
    }
    for (const auto& owned : a->Components()) if (auto* pp = dynamic_cast<UPostProcessComponent*>(owned.get())) {
        ImGui::PushID(pp);
        if (ImGui::CollapsingHeader("Post Process Component", ImGuiTreeNodeFlags_DefaultOpen)) DrawPostProcessVolumeDetails(*pp);
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::BeginDisabled(playing_);
    auto reflectedFilter=[](const char* name) { return MatchesDetail(name); };
    auto reflectedBegin=[&]() { PushUndo(); };
    const auto hasProps=[&](const std::string& type, EClassKind kind) {
        const auto props=AllProps(type,kind);
        return std::any_of(props.begin(),props.end(),[&](const FPropInfo* prop){ return (prop->flags & PF_Editable) && !(prop->flags & PF_CustomUI) && reflectedFilter(prop->name); });
    };
    bool anyProps=hasProps(a->TypeName(), EClassKind::Actor);
    for (const auto& component : a->Components()) if (!component->unknownTypePlaceholder)
        anyProps = anyProps || hasProps(std::string(component->TypeName()), EClassKind::Component);
    if (anyProps && ImGui::CollapsingHeader("Properties", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushID(a);
        DrawReflectedDetails(a, a->TypeName(), EClassKind::Actor, reflectedFilter, reflectedBegin);
        ImGui::PopID();
        for (const auto& component : a->Components()) {
            if (component->unknownTypePlaceholder) continue;
            ImGui::PushID(component.get());
            DrawReflectedDetails(component.get(), std::string(component->TypeName()), EClassKind::Component, reflectedFilter, reflectedBegin);
            ImGui::PopID();
        }
    }
    ImGui::EndDisabled();
    gFilteringDetails=false;
}

void EditorEngine::DrawActorTransformDetails(AActor& actor)
{
    glm::vec3 loc=actor.RootComponent->relLocation;
    if(MatchesDetail("Location Position")) { const bool changed=EDITOR_LOCKED_VALUES("Location",&loc.x,3,.05f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) actor.SetActorLocation(loc);
        ImGui::BeginDisabled(glm::all(glm::equal(loc, glm::vec3(0)))); if (ImGui::SmallButton("Reset Location") && TryPushUndo()) actor.SetActorLocation(glm::vec3(0)); ImGui::EndDisabled(); }
    glm::vec3 rot=actor.GetActorRotation();
    if(MatchesDetail("Rotation")) { const bool changed=EDITOR_LOCKED_VALUES("Rotation",&rot.x,3,1.f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) actor.SetActorRotation(rot);
        ImGui::BeginDisabled(glm::all(glm::equal(rot, glm::vec3(0)))); if (ImGui::SmallButton("Reset Rotation") && TryPushUndo()) actor.SetActorRotation(glm::vec3(0)); ImGui::EndDisabled(); }
    glm::vec3 scl=actor.GetActorScale();
    if(MatchesDetail("Scale")) { const bool changed=EDITOR_LOCKED_VALUES("Scale",&scl.x,3,.05f,.01f,100.f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) actor.SetActorScale(scl);
        ImGui::BeginDisabled(glm::all(glm::equal(scl, glm::vec3(1)))); if (ImGui::SmallButton("Reset Scale") && TryPushUndo()) actor.SetActorScale(glm::vec3(1)); ImGui::EndDisabled(); }
}

bool EditorEngine::DrawMaterialFields(Material& m, UMeshComponent* componentTarget)
{
    FEditorMaterialDraft edited = MakeEditorMaterialDraft(m);
    bool ch = false;
    bool reloadTexture = false;
    bool anyItemActive = false;
    auto track = [&](bool changed)
    {
        anyItemActive |= ImGui::IsItemActive();
        ch |= changed;
    };

    int blendMode = edited.blendMode == EMaterialBlendMode::Translucent ? 1 : 0;
    const char* blendModes[] = { "Opaque", "Translucent" };
    bool blendChanged = false;
    if (MatchesDetail("Blend Mode")) { blendChanged = ImGui::Combo("Blend Mode", &blendMode, blendModes, 2); track(blendChanged); }
    if (blendChanged)
        edited.blendMode = blendMode == 1 ? EMaterialBlendMode::Translucent : EMaterialBlendMode::Opaque;
    if (MatchesDetail("Two Sided")) track(ImGui::Checkbox("Two Sided", &edited.twoSided));

    ImGui::BeginDisabled(edited.blendMode != EMaterialBlendMode::Translucent);
    if (MatchesDetail("Opacity")) track(ImGui::SliderFloat("Opacity", &edited.opacity, 0.0f, 1.0f));
    if (edited.blendMode == EMaterialBlendMode::Translucent && MatchesDetail("Ray Traced Glass"))
    {
        bool enabled = edited.rayTracedGlass;
        const bool changed = ImGui::Checkbox("Ray Traced Glass", &enabled);
        if (changed) edited.SetRayTracedGlass(enabled);
        track(changed);
    }
    ImGui::BeginDisabled(!edited.rayTracedGlass);
    if (MatchesDetail("Refraction")) track(ImGui::DragFloat("Refraction", &edited.refraction, 0.01f, 1.0f, 2.42f, "%.2f"));
    if (MatchesDetail("Transmittance Color")) track(EDITOR_LOCKED_VALUES("Transmittance Color", &edited.transmittanceColor.x, 3, .01f, 0.f, 1.f, true));
    if (MatchesDetail("Transmittance Distance")) track(ImGui::DragFloat("Transmittance Distance", &edited.transmittanceDistance,
                           0.05f, 0.0001f, 10000.0f, "%.3f"));
    if (MatchesDetail("Cast Ray Traced Shadows")) track(ImGui::Checkbox("Cast Ray Traced Shadows", &edited.castRayTracedShadows));
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (edited.blendMode == EMaterialBlendMode::Translucent && edited.rayTracedGlass)
    {
        const FRenderFeatures features = ResolveRenderFeatures(activeRS().features, activeRS().shadingModel,
            playing_ ? std::optional<int>{} : std::optional<int>{EditorViewportShading()}, ActiveWorld().GetScene().renderOverrides).features;
        const bool available = features.rayTracing && features.rayTracedTranslucency &&
            uiStats_.activeRayBackend != ERayBackendKind::None;
        if (!available && MatchesDetail("Ray-traced translucency"))
            ImGui::TextColored(ImVec4(0.88f, 0.66f, 0.35f, 1.0f),
                "Ray-traced translucency unavailable: using safe opaque/local fallback.");
    }

    if (MatchesDetail("Base Color")) track(EDITOR_LOCKED_VALUES("Base Color", &edited.baseColor.x, 3, .01f, 0.f, 1.f, true));
    if (MatchesDetail("Metallic")) track(ImGui::SliderFloat("Metallic", &edited.metallic, 0.0f, 1.0f));
    if (MatchesDetail("Specular")) track(ImGui::SliderFloat("Specular", &edited.specular, 0.0f, 1.0f));
    if (MatchesDetail("Roughness")) track(ImGui::SliderFloat("Roughness", &edited.roughness, 0.0f, 1.0f));
    if (MatchesDetail("AO")) track(ImGui::SliderFloat("AO", &edited.ao, 0.0f, 1.0f));
    if (MatchesDetail("Micro Occlusion")) track(ImGui::SliderFloat("Micro Occlusion", &edited.microOcclusion, 0.0f, 1.0f));
    if (MatchesDetail("Emissive")) track(EDITOR_LOCKED_VALUES("Emissive", &edited.emissive.x, 3, .01f, 0.f, 0.f, true));

    const void* materialDialogOwner=componentTarget ? static_cast<const void*>(componentTarget) : static_cast<const void*>(&m);
    if (MatchesDetail("Texture Diffuse")) {
    const std::string tex = edited.diffuseTexPath.empty() ? "(none)" : edited.diffuseTexPath;
    ImGui::Text("Texture: %s", tex.c_str());
    ImGui::Button("Set Diffuse Texture  (drop image / click)", ImVec2(-1, 0));
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_TEX"))
        { std::string path; if (EditorLegacyPathFromUtf8((const char*)pl->Data, path)) { edited.diffuseTexPath = CopyToContent(path); reloadTexture = true; content_.clear(); ScanContent(); ch = true; } }
        ImGui::EndDragDropTarget();
    }
    const auto diffuseDialogId=ImGui::GetItemID();
    if (ImGui::IsItemClicked()) fileDialogs_.Request(diffuseDialogId,materialDialogOwner,false);
    try {
        const auto selectedPath = fileDialogs_.Consume(diffuseDialogId,materialDialogOwner);
        std::string p; if (!selectedPath.empty() && !EditorLegacyPathFromUtf8(selectedPath.generic_u8string(),p)) cbStatus_="Selected path is unsupported by the renderer code page.";
        if (!p.empty()) { edited.diffuseTexPath = CopyToContent(p); reloadTexture = true; content_.clear(); ScanContent(); ch = true; }
    } catch (const std::exception& e) { cbStatus_=std::string("Could not apply selected file: ")+e.what(); }
    if (!edited.diffuseTexPath.empty() && ImGui::SmallButton("Clear Texture"))
    { edited.diffuseTexPath.clear(); reloadTexture = true; ch = true; }

    }

    auto textureSlot = [&](const char* label, std::string& path, bool disabled) {
        if (!MatchesDetail(label)) return;
        ImGui::PushID(label);
        ImGui::BeginDisabled(disabled);
        ImGui::Text("%s: %s", label, path.empty() ? "(none)" : path.c_str());
        ImGui::Button("Set texture (drop image / click)", ImVec2(-1, 0));
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_TEX")) {
                std::string picked;
                if (EditorLegacyPathFromUtf8((const char*)payload->Data, picked)) {
                    path = CopyToContent(picked); reloadTexture = true; content_.clear(); ScanContent(); ch = true;
                }
            }
            ImGui::EndDragDropTarget();
        }
        const auto dialogId=ImGui::GetItemID();
        if (ImGui::IsItemClicked()) fileDialogs_.Request(dialogId,materialDialogOwner,false);
        try {
            const auto selectedPath = fileDialogs_.Consume(dialogId,materialDialogOwner);
            std::string picked; if (!selectedPath.empty() && !EditorLegacyPathFromUtf8(selectedPath.generic_u8string(),picked)) cbStatus_="Selected path is unsupported by the renderer code page.";
            if (!picked.empty()) { path = CopyToContent(picked); reloadTexture = true; content_.clear(); ScanContent(); ch = true; }
        } catch (const std::exception& e) { cbStatus_=std::string("Could not apply selected file: ")+e.what(); }
        if (!path.empty() && ImGui::SmallButton("Clear")) { path.clear(); reloadTexture = true; ch = true; }
        ImGui::EndDisabled();
        ImGui::PopID();
    };
    const int materialShading = playing_ ? activeRS().shadingModel : EditorViewportShading();
    const bool mapsUnavailable = RHIBackend() == ERHIBackend::OpenGL;
    textureSlot("Normal Texture", edited.normalTexPath, mapsUnavailable || materialShading == 0);
    textureSlot("ORM Texture", edited.ormTexPath, mapsUnavailable);
    textureSlot("Emissive Texture", edited.emissiveTexPath, mapsUnavailable);
    if (MatchesDetail("Tessellation")) track(ImGui::Checkbox("Tessellation", &edited.bTessellation));
    textureSlot("Displacement Texture", edited.displacementTexPath, false);
    if (MatchesDetail("Displacement Magnitude")) track(ImGui::DragFloat("Displacement Magnitude", &edited.displacementMagnitude, 0.01f));
    if (MatchesDetail("Displacement Center")) track(ImGui::SliderFloat("Displacement Center", &edited.displacementCenter, 0.0f, 1.0f));

    if (componentTarget && activeMaterialUndoTarget_ != componentTarget)
    {
        activeMaterialUndoTarget_ = componentTarget;
        materialUndoCaptured_ = false;
    }
    if (ch)
    {
        auto captureUndo = [&]
        {
            if (!materialUndoCaptured_)
            {
                PushUndo();
                materialUndoCaptured_ = true;
            }
        };
        if (componentTarget) {
            CommitEditorComponentMaterialEdit(*componentTarget, edited, reloadTexture, captureUndo);
        } else
            CommitEditorMaterialEdit(m, edited, reloadTexture, {});
    }
    if (componentTarget && !anyItemActive)
    {
        activeMaterialUndoTarget_ = nullptr;
        materialUndoCaptured_ = false;
    }
    return ch;
}

void EditorEngine::DrawMeshDetails(UMeshComponent& mc)
{
    static bool meshOpen=true, materialOpen=true;
    char info[64]; if(mc.mesh) std::snprintf(info,sizeof(info),"%s tris",FormatCount(static_cast<size_t>(mc.mesh->triangleCount())).c_str()); else std::snprintf(info,sizeof(info),"No mesh");
    EditorWidgets::SectionHeader(u8"\ue061 Mesh",info,&meshOpen);
    if(meshOpen) {
    ImGui::BeginDisabled(playing_);
    if (auto* landscape = dynamic_cast<ULandscapeComponent*>(&mc)) {
        auto& gridDrag = gridDrag_;
        if (landscape->NumX < 4 || landscape->NumX > 64 || landscape->NumZ < 4 || landscape->NumZ > 64 ||
            landscape->Heights.size() != size_t(landscape->NumX)*landscape->NumZ) landscape->Rebuild();
        landscape->ClampSelection();
        if (!gDetailsFilter.IsActive()) ImGui::SeparatorText("Landscape");
        auto drawGrid = [&](const char* label, bool isX) {
            if (!MatchesDetail(label)) return;
            int value = isX ? landscape->NumX : landscape->NumZ;
            bool changed = ImGui::DragInt(label, &value, 1, 4, 64);
            if (ImGui::IsItemActivated()) {
                PushUndo(); gridDrag.owner=landscape; gridDrag.x=landscape->NumX; gridDrag.z=landscape->NumZ;
                gridDrag.heights=landscape->Heights;
            }
            if (changed && gridDrag.owner==landscape)
                landscape->ResizeFromReference(isX ? value : landscape->NumX, isX ? landscape->NumZ : value,
                                               gridDrag.x, gridDrag.z, gridDrag.heights);
            if (ImGui::IsItemDeactivated()) { gridDrag.owner=nullptr; gridDrag.heights.clear(); }
        };
        drawGrid("Grid X",true); drawGrid("Grid Z",false);
        float spacing=landscape->Spacing, scale=landscape->HeightScale;
        int samples=landscape->SamplesPerSpan;
        if (MatchesDetail("Spacing")) { bool changed=ImGui::DragFloat("Spacing", &spacing, .05f, .01f, 1000.f); SnapshotDetailsEditStart(); if (changed) { landscape->Spacing=spacing; landscape->Rebuild(); } }
        if (MatchesDetail("Samples per span")) { bool changed=ImGui::DragInt("Samples per span", &samples, 1, 1, 16); SnapshotDetailsEditStart(); if (changed) { landscape->SamplesPerSpan=samples; landscape->Rebuild(); } }
        if (MatchesDetail("Height scale")) { bool changed=ImGui::DragFloat("Height scale", &scale, .05f); SnapshotDetailsEditStart(); if (changed) { landscape->HeightScale=scale; landscape->Rebuild(); } }
        if (MatchesDetail("Point X")) ImGui::SliderInt("Point X", &landscape->SelectedX, 0, landscape->NumX-1);
        if (MatchesDetail("Point Z")) ImGui::SliderInt("Point Z", &landscape->SelectedZ, 0, landscape->NumZ-1);
        landscape->ClampSelection();
        if (MatchesDetail("Bake to Mesh") && ImGui::Button("Bake to Mesh")) {
            std::string path; if (BakeLandscape(*landscape,path)) cbStatus_="Baked: "+path; else cbStatus_="Could not bake landscape";
        }
        if (MatchesDetail("Point height")) {
            float height=landscape->Heights[landscape->SelectedZ*landscape->NumX+landscape->SelectedX];
            bool changed=ImGui::DragFloat("Point height", &height, .05f); SnapshotDetailsEditStart();
            if (changed) landscape->SetHeight(landscape->SelectedX,landscape->SelectedZ,height);
        }
    }
    if(!gDetailsFilter.IsActive()) ImGui::SeparatorText("Mesh Component");
    const std::string ref = mc.meshRef.empty()
        ? (mc.mesh ? "(in-memory mesh)" : "(none)") : mc.meshRef;
    if(MatchesDetail("Mesh Asset")) ImGui::Text("Mesh: %s", ref.c_str());
    if (mc.mesh && MatchesDetail("Triangles")) ImGui::Text("Triangles: %s", FormatCount(static_cast<size_t>(mc.mesh->triangleCount())).c_str());
    if (MatchesDetail("Max Draw Distance")) {
        float distance = mc.MaxDrawDistance;
        const bool changed=ImGui::DragFloat("Max Draw Distance", &distance, 0.1f, 0.f, 100000.f);
        SnapshotDetailsEditStart();
        if (changed) {
            mc.MaxDrawDistance = std::max(0.f, distance); mc.MarkRenderStateDirty();
        }
    }
    if (MatchesDetail("Cast Shadow")) {
        bool cast = mc.bCastShadow;
        if (ImGui::Checkbox("Cast Shadow", &cast)) { PushUndo(); mc.bCastShadow = cast; mc.MarkRenderStateDirty(); }
    }

    {
        std::istringstream iss(mc.meshRef);
        std::string kind; iss >> kind;
        float r = 1.0f; int sw = 28, sh = 14;
        glm::vec3 cube(1.0f); glm::vec2 plane(5.0f);
        if (mc.meshRef == "/Engine/BasicShapes/Sphere.mesh") kind = "Sphere";
        else if (mc.meshRef == "/Engine/BasicShapes/Cube.mesh") kind = "Cube";
        else if (mc.meshRef == "/Engine/BasicShapes/Plane.mesh") kind = "Plane";
        else if (kind == "Sphere") iss >> r >> sw >> sh;
        else if (kind == "Cube") iss >> cube.x >> cube.y >> cube.z;
        else if (kind == "Plane") iss >> plane.x >> plane.y;

        if (kind == "Sphere" || kind == "Cube" || kind == "Plane")
        {
            if(!gDetailsFilter.IsActive()) {
                ImGui::SeparatorText("Shape parameters");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Changes the shared mesh for this shape value.");
            }
            bool changed = false, finished = false;
            auto track = [&](bool value) {
                changed |= value;
                if (ImGui::IsItemActivated()) PushUndo();
                finished |= ImGui::IsItemDeactivatedAfterEdit();
            };
            if (kind == "Sphere")
            {
                if(MatchesDetail("Segments W")) track(ImGui::SliderInt("Segments W", &sw, 3, 128));
                if(MatchesDetail("Segments H")) track(ImGui::SliderInt("Segments H", &sh, 2, 128));
                if(MatchesDetail("Mesh Radius")) track(ImGui::DragFloat("Mesh Radius", &r, 0.02f, 0.05f, 100.0f));
            }
            else if (kind == "Cube" && MatchesDetail("Half extents")) track(EDITOR_LOCKED_VALUES("Half extents", &cube.x, 3, 0.02f, 0.05f, 100.0f));
            else if (kind == "Plane" && MatchesDetail("Mesh size")) track(EDITOR_LOCKED_VALUES("Mesh size", &plane.x, 2, 0.02f, 0.05f, 100.0f));

            if (changed)
            {
                FlushRenderingCommands();
                char buf[128];
                if (kind == "Sphere") std::snprintf(buf, sizeof(buf), "Sphere %g %d %d", r, sw, sh);
                else if (kind == "Cube") std::snprintf(buf, sizeof(buf), "Cube %g %g %g", cube.x, cube.y, cube.z);
                else std::snprintf(buf, sizeof(buf), "Plane %g %g", plane.x, plane.y);
                mc.meshRef = buf;
                if (kind == "Sphere" && r == 1.0f && sw == 28 && sh == 14) mc.meshRef = "/Engine/BasicShapes/Sphere.mesh";
                else if (kind == "Cube" && cube == glm::vec3(1.0f)) mc.meshRef = "/Engine/BasicShapes/Cube.mesh";
                else if (kind == "Plane" && plane == glm::vec2(5.0f)) mc.meshRef = "/Engine/BasicShapes/Plane.mesh";
                if (shapePreviewTarget_ && shapePreviewTarget_ != &mc) FinalizeShapePreview();
                if (!shapePreview_) shapePreview_ = std::make_unique<UMesh>();
                std::unique_ptr<UMesh> generated(kind == "Sphere" ? UMesh::GenerateSphere(r, sw, sh) :
                    kind == "Cube" ? UMesh::GenerateCube(cube) : UMesh::GeneratePlane(plane));
                shapePreview_->vertices = std::move(generated->vertices);
                shapePreview_->indices = std::move(generated->indices);
                shapePreview_->FinalizeGeometry();
                shapePreviewTarget_ = &mc;
                mc.mesh = shapePreview_.get();
                mc.MarkRenderStateDirty();
            }
            if (finished) FinalizeShapePreview();
        }
    }

    if(!gDetailsFilter.IsActive()) {
        ImGui::SeparatorText("Component transform");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Changes only this actor's placement.");
    }
    glm::vec3 mloc=mc.relLocation;
    if(MatchesDetail("Position Location")) { const bool changed=EDITOR_LOCKED_VALUES("Position",&mloc.x,3,.05f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) mc.SetRelativeLocation(mloc); }
    glm::vec3 mrot=mc.relRotation;
    if(MatchesDetail("Rotation")) { const bool changed=EDITOR_LOCKED_VALUES("Rotation",&mrot.x,3,1.f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) mc.SetRelativeRotation(mrot); }
    glm::vec3 mscl=mc.relScale;
    if(MatchesDetail("Scale")) { const bool changed=EDITOR_LOCKED_VALUES("Scale",&mscl.x,3,.05f,.01f,100.f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) mc.SetRelativeScale(mscl); }

    if(!dynamic_cast<ULandscapeComponent*>(&mc) && MatchesDetail("Mesh Asset")) {
    ImGui::Button(mc.mesh ? "Replace Mesh  (drop asset / click)"
                           : "Assign Mesh  (drop asset / click)", ImVec2(-1, 0));
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_MESH"))
            ReplaceMeshFromAsset(mc, std::filesystem::u8path(static_cast<const char*>(pl->Data)));
        ImGui::EndDragDropTarget();
    }
    const auto meshDialogId=ImGui::GetItemID();
    if (ImGui::IsItemClicked()) fileDialogs_.Request(meshDialogId,&mc,false);
    ReplaceMeshFromAsset(mc, fileDialogs_.Consume(meshDialogId, &mc));
    }
    ImGui::EndDisabled();
    }
    EditorWidgets::SectionHeader(u8"\ue1dd Material", mc.mesh ? "" : "None", &materialOpen);
    if (mc.mesh && materialOpen)
    {
        ImGui::BeginDisabled(playing_);
        // ---- Shared Material ASSET slot (Content/*.material) ----
        if(MatchesDetail("Material Asset")) {
        ImGui::Text("Asset: %s", mc.materialRef.empty() ? "(none -- using override/mesh)" : mc.materialRef.c_str());
        ImGui::Button(mc.materialRef.empty() ? "Assign Material  (drop / pick)"
                                              : "Change Material  (drop / pick)", ImVec2(-1, 0));
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_MAT"))
            { std::string path; if (EditorLegacyPathFromUtf8((const char*)pl->Data, path)) { PushUndo(); mc.materialRef = path;
              mc.sharedMaterial = UMaterial::Resolve(mc.materialRef); mc.MarkRenderStateDirty(); } }
            ImGui::EndDragDropTarget();
        }
        if (ImGui::IsItemClicked()) ImGui::OpenPopup("PickMat");
        if (ImGui::BeginPopup("PickMat"))
        {
            bool any = false;
            for (const FEditorContentAsset& e : content_)
                if (e.category == "Material")
                { const std::string label = e.relativePath.generic_u8string();
                  any = true; if (ImGui::MenuItem(label.c_str(), nullptr, false, e.codePageSupported))
                    { std::string path; if (EditorLegacyPathFromUtf8(ResolveEditorContentPath(contentDir_, e).generic_u8string(), path)) { PushUndo(); mc.materialRef = path;
                      mc.sharedMaterial = UMaterial::Resolve(mc.materialRef); mc.MarkRenderStateDirty(); } }
                  if (!e.codePageSupported && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("code page unsupported name"); }
            if (!any) ImGui::TextDisabled("(no .material in Content/)");
            ImGui::EndPopup();
        }
        if (!mc.materialRef.empty())
        {
            ImGui::SameLine(); if (ImGui::SmallButton("Edit")) OpenMaterialEditor(mc.materialRef);
            ImGui::SameLine(); if (ImGui::SmallButton("Clear"))
            { PushUndo(); mc.materialRef.clear(); mc.sharedMaterial = nullptr; mc.MarkRenderStateDirty(); }
        }

        }
        // Per-instance texture repeat (this object only, not the shared material).
        if(MatchesDetail("Texture Tiling")) {
        glm::vec2 tiling = mc.uvTiling;
        const bool tilingChanged=EDITOR_LOCKED_VALUES("Texture Tiling", &tiling.x, 2, 0.05f, 0.01f, 256.0f);
        SnapshotDetailsEditStart();
        if (tilingChanged)
        { mc.uvTiling = tiling; mc.MarkRenderStateDirty(); }
        }
        if(!gDetailsFilter.IsActive()) ImGui::Separator();

        if (mc.sharedMaterial)   // editing the shared asset -> affects every user
        {
            if(!gDetailsFilter.IsActive()) ImGui::TextColored(ImVec4(0.7f, 0.8f, 0.9f, 1), "Shared asset -- edits affect all users.");
            DrawMaterialFields(*mc.sharedMaterial);
            if (!gDetailsFilter.IsActive() && ImGui::Button("Save to .material"))
            { mc.materialRef = SaveMaterialAsset(mc.materialRef, *mc.sharedMaterial);
              mc.sharedMaterial = UMaterial::Resolve(mc.materialRef); mc.MarkRenderStateDirty(); }
        }
        else                      // per-instance override (or the mesh's own default)
        {
            Material& displayed = mc.hasMaterialOverride ? mc.materialOverride : mc.mesh->material;
            DrawMaterialFields(displayed, &mc);
        }
        ImGui::EndDisabled();
    }
}

void EditorEngine::DrawCollisionDetails(UShapeComponent& phys)
{
    glm::vec3 off=phys.relLocation;
    if(MatchesDetail("Position Location")) { const bool changed=EDITOR_LOCKED_VALUES("Position",&off.x,3,.05f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) phys.SetRelativeLocation(off); }
    glm::vec3 rot=phys.relRotation;
    if(MatchesDetail("Rotation")) { const bool changed=EDITOR_LOCKED_VALUES("Rotation",&rot.x,3,1.f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) phys.SetRelativeRotation(rot); }
    glm::vec3 scale=phys.relScale;
    if(MatchesDetail("Scale")) { const bool changed=EDITOR_LOCKED_VALUES("Scale",&scale.x,3,.05f,.01f,1000.f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) phys.SetRelativeScale(scale); }
    if(phys.GetShape()==EShape::Sphere && MatchesDetail("Radius")) { auto* sphere=static_cast<USphereComponent*>(&phys); float next=sphere->radius; bool changed=ImGui::DragFloat("Radius (size)",&next,.05f,.01f,1000.f); SnapshotDetailsEditStart(); if(changed) sphere->radius=next; }
    else if(phys.GetShape()==EShape::Box && MatchesDetail("Half Extents")) { auto* box=static_cast<UBoxComponent*>(&phys); auto next=box->halfExtents; bool changed=EDITOR_LOCKED_VALUES("Half Extents (size)",&next.x,3,.05f,.01f,1000.f); SnapshotDetailsEditStart(); if(changed) box->halfExtents=next; }
    bool simulate=phys.bSimulate;
    if(MatchesDetail("Simulate Physics")) { if(ImGui::Checkbox("Simulate Physics",&simulate)) { PushUndo(); phys.bSimulate=simulate; } }
    ImGui::BeginDisabled(!phys.bSimulate);
    if(MatchesDetail("Mass")) { float next=phys.mass; bool changed=ImGui::DragFloat("Mass",&next,.1f,0.f,100.f); SnapshotDetailsEditStart(); if(changed) phys.mass=next; }
    if(MatchesDetail("Restitution")) { float next=phys.restitution; bool changed=ImGui::DragFloat("Restitution",&next,.01f,0.f,1.f); SnapshotDetailsEditStart(); if(changed) phys.restitution=next; }
    if(MatchesDetail("Friction")) { float next=phys.friction; bool changed=ImGui::DragFloat("Friction",&next,.01f,0.f,1.f); SnapshotDetailsEditStart(); if(changed) phys.friction=next; }
    bool gravity=phys.bAffectedByGravity;
    if(MatchesDetail("Affected by Gravity")) { if(ImGui::Checkbox("Affected by Gravity",&gravity)) { PushUndo(); phys.bAffectedByGravity=gravity; } }
    ImGui::EndDisabled();
}

void EditorEngine::DrawLightDetails(ALight& light)
{
    LightComponent* lc = light.lightComp;
    if(!gDetailsFilter.IsActive()) {
        if (dynamic_cast<EnvironmentLightComponent*>(lc)) ImGui::SeparatorText("Environment Light (GI)");
        else if (dynamic_cast<UDirectionalLightComponent*>(lc)) ImGui::SeparatorText("Directional Light");
        else ImGui::SeparatorText("Point Light");
    }
    if(MatchesDetail("Light Color")) { auto next=lc->LightColor; bool changed=EDITOR_LOCKED_VALUES("Light Color", &next.x, 3, .01f, 0.f, 1.f, true); SnapshotDetailsEditStart(); if(changed) lc->LightColor=next; }
    if(MatchesDetail("Intensity")) { auto next=lc->LightIntensity; bool changed=EDITOR_LOCKED_VALUES("Intensity", &next.x, 3, .05f, 0.f, 50.f); SnapshotDetailsEditStart(); if (changed) { lc->LightIntensity=next; lc->MarkRenderDynamicDataDirty(); } }

    if (auto* point = dynamic_cast<PointLightComponent*>(lc)) {
        if (MatchesDetail("Attenuation Radius")) {
            float next=point->AttenuationRadius; bool changed=ImGui::DragFloat("Attenuation Radius", &next, .1f, 0.f, 100000.f);
            SnapshotDetailsEditStart();
            if (changed) { point->AttenuationRadius=next; point->MarkRenderDynamicDataDirty(); }
        }
    }
    if (auto* sun = dynamic_cast<UDirectionalLightComponent*>(lc)) {
        if (MatchesDetail("Direction")) {
            const auto d = sun->Direction();
            ImGui::Text("Direction (rotation)   %.2f  %.2f  %.2f", d.x, d.y, d.z);
        }
        if (MatchesDetail("Cast Shadows")) {
            bool enabled = sun->castShadows;
            if (ImGui::Checkbox("Cast Shadows", &enabled)) { PushUndo(); sun->castShadows = enabled; }
        }
    }
    if (auto* el = dynamic_cast<EnvironmentLightComponent*>(lc))
    {
        // Sky image (HDRI / image): an actor-placed sky texture. Dropping or
        // picking copies it into Content/ so it serializes with the world and
        // is restored on reload. When set, it overrides the gradient + the
        // global sky in every render mode.
        if(MatchesDetail("Sky Image HDRI")) {
        ImGui::SeparatorText("Sky Image (HDRI)");
        ImGui::Text("Image: %s", el->skyTexPath.empty() ? "(none -- gradient)" : el->skyTexPath.c_str());
        ImGui::Button("Set Sky Image  (drop image / click)", ImVec2(-1, 0));
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_TEX"))
            { std::string path; if (EditorLegacyPathFromUtf8((const char*)pl->Data, path)) { FlushRenderingCommands(); PushUndo(); el->skyTexPath = CopyToContent(path); content_.clear(); ScanContent(); } }
            ImGui::EndDragDropTarget();
        }
        const auto skyDialogId=ImGui::GetItemID();
        if (ImGui::IsItemClicked()) fileDialogs_.Request(skyDialogId,el,false);
        try {
            const auto selectedPath = fileDialogs_.Consume(skyDialogId,el);
        std::string p; if (!selectedPath.empty() && !EditorLegacyPathFromUtf8(selectedPath.generic_u8string(),p)) cbStatus_="Selected path is unsupported by the renderer code page.";
            if (!p.empty()) { FlushRenderingCommands(); PushUndo(); el->skyTexPath = CopyToContent(p); content_.clear(); ScanContent(); }
        } catch (const std::exception& e) { cbStatus_=std::string("Could not apply selected file: ")+e.what(); }
        if (!el->skyTexPath.empty() && ImGui::SmallButton("Clear Sky Image")) { FlushRenderingCommands(); PushUndo(); el->skyTexPath.clear(); }
        ImGui::Separator();

        }
        // Time of day (sun position): one slider drives the whole day look
        // (sky gradient + light color/intensity) via applyTimeOfDay.
        if(MatchesDetail("Time of Day Hour Sunrise Noon Sunset Night")) {
        ImGui::SeparatorText("Time of Day (sun position)");
        float tod = el->timeOfDay;
        const bool timeOfDayChanged = ImGui::SliderFloat("Hour (0=night 12=noon 24=night)", &tod, 0.0f, 24.0f, "%.1f h");
        SnapshotDetailsEditStart();
        if (timeOfDayChanged)
        { el->timeOfDay = tod; EnvironmentLightComponent::applyTimeOfDay(*el, tod); }
        auto preset = [&](const char* label, float h)
        {
            if (ImGui::SmallButton(label))
            { PushUndo(); el->timeOfDay = h; EnvironmentLightComponent::applyTimeOfDay(*el, h); }
        };
        preset("Sunrise", 7.0f);  ImGui::SameLine();
        preset("Noon",   12.0f);  ImGui::SameLine();
        preset("Sunset", 17.0f);  ImGui::SameLine();
        preset("Night",   0.0f);
        ImGui::Separator();

        }
        if(MatchesDetail("Sky Horizon")) { auto next=el->horizonColor; bool changed=EDITOR_LOCKED_VALUES("Sky Horizon", &next.x, 3, .01f, 0.f, 1.f, true); SnapshotDetailsEditStart(); if(changed) el->horizonColor=next; }
        if(MatchesDetail("Sky Zenith")) { auto next=el->zenithColor; bool changed=EDITOR_LOCKED_VALUES("Sky Zenith", &next.x, 3, .01f, 0.f, 1.f, true); SnapshotDetailsEditStart(); if(changed) el->zenithColor=next; }
        if(MatchesDetail("Sky Exponent")) { float next=el->skyExp; bool changed=ImGui::DragFloat("Sky Exponent", &next, .02f, .05f, 8.f); SnapshotDetailsEditStart(); if(changed) el->skyExp=next; }
        if(!gDetailsFilter.IsActive()) ImGui::TextDisabled("Drives hemisphere GI + sky (all render modes)");
    }
    else if(MatchesDetail("Position"))
        ImGui::TextDisabled("Position = actor transform (Root)");
}

void EditorEngine::DrawScriptDetails(AActor& actor, UScriptComponent& script)
{
    if(!gDetailsFilter.IsActive()) ImGui::SeparatorText("Script Component");
    bool enabled = script.IsEnabled();
    if (MatchesDetail("Enabled") && ImGui::Checkbox("Enabled", &enabled))
    { PushUndo(); script.SetEnabled(enabled); }

    if(MatchesDetail("Script Path Validation Assign Import")) {
    const std::string current = script.ScriptPath().empty()
        ? "Unassigned" : script.ScriptPath().generic_u8string();
    ImGui::TextWrapped("Script: %s", current.c_str());
    if (!scriptValidation_.empty() && detailComp_ == DetailScriptBase + gCurrentScriptIndex)
        ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.30f, 1.0f), "%s", scriptValidation_.c_str());
    else if (script.ScriptPath().empty())
        ImGui::TextDisabled("Validation: unassigned (valid; it will not execute)");
    else
        ImGui::TextDisabled("Validation: assigned for the next Play session");

    auto assign = [&](const std::filesystem::path& selected)
    {
        detailComp_ = DetailScriptBase + gCurrentScriptIndex;
        detailSelectedComponent_ = &script;
        const auto result = AssignEditorLuaScript(script, selected, contentDir_, [&] { PushUndo(); });
        scriptValidation_ = result.validationMessage;
        if (result.succeeded) { content_.clear(); ScanContent(); }
    };

    if (ImGui::Button("Create & Assign")) { scriptValidation_.clear(); ImGui::OpenPopup("NewActorScript"); }
    std::filesystem::path createdScript;
    if (DrawEditorLuaScriptDialog("NewActorScript", contentDir_, std::filesystem::u8path(cbFolder_), false, createdScript, scriptValidation_)) {
        const std::string launchStatus = scriptValidation_;
        assign(createdScript);
        if (!scriptValidation_.empty()) scriptValidation_ = "Assignment failed: " + scriptValidation_;
        if (!launchStatus.empty()) scriptValidation_ += (scriptValidation_.empty() ? "" : "\n") + launchStatus;
        cbRescan_ = true;
        cbSelected_ = createdScript.lexically_relative(std::filesystem::absolute(std::filesystem::u8path(contentDir_))).generic_u8string();
        NavigateContentFolder(std::filesystem::u8path(cbSelected_).parent_path().generic_u8string());
    }
    ImGui::Button(script.ScriptPath().empty()
        ? "Assign Script  (drop / choose)" : "Change Script  (drop / choose)", ImVec2(-1, 0));
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(EditorLuaAssetPayload))
            assign(std::filesystem::u8path(static_cast<const char*>(payload->Data)));
        ImGui::EndDragDropTarget();
    }
    if (ImGui::IsItemClicked()) ImGui::OpenPopup("PickScriptAsset");
    std::filesystem::path pickedScript;
    if (ImGui::BeginPopup("PickScriptAsset"))
    {
        bool any = false;
        for (size_t assetIndex = 0; assetIndex < content_.size(); ++assetIndex)
        {
            const FEditorContentAsset& entry = content_[assetIndex];
            const auto path = SelectEditorScriptAsset(contentDir_, content_, assetIndex);
            if (!path.empty())
            {
                any = true;
                const std::string label = entry.relativePath.generic_u8string();
                if (ImGui::MenuItem(label.c_str())) pickedScript = path;
            }
        }
        if (!any) ImGui::TextDisabled("(no .lua files beneath Content/Scripts)");
        ImGui::EndPopup();
    }
    // Assignment refreshes content_; do it only after iteration has ended so
    // the popup never retains an invalidated vector reference/iterator.
    if (!pickedScript.empty()) assign(pickedScript);

    const bool scriptDialogClicked=ImGui::Button("Import External .lua...");
    const auto scriptDialogId=ImGui::GetItemID();
    if (scriptDialogClicked) fileDialogs_.Request(scriptDialogId,&script,true);
    try {
        const auto selected = fileDialogs_.Consume(scriptDialogId,&script);
        if (!selected.empty()) assign(selected);
    } catch (const std::exception& e) { cbStatus_=std::string("Could not apply selected file: ")+e.what(); }
    if (!script.ScriptPath().empty())
    {
        ImGui::SameLine();
        if (ImGui::Button("Clear"))
        { PushUndo(); script.ClearScriptPath(); scriptValidation_.clear(); }
    }
    }
    if (!script.ScriptPath().empty() || !script.Properties().empty()) {
        auto* service=subsystems_.Get<UScriptSubsystem>();
        const bool inspected=script.ScriptPath().empty() ? false : (playing_ ? !script.PropertyDefaults().empty() : service && script.RefreshEditorProperties(*service));
        if (!inspected && !playing_ && !script.ScriptPath().empty()) ImGui::TextDisabled("Could not inspect script Properties.");
        if (playing_ && !inspected) ImGui::TextDisabled("Stored Properties (read-only during Play)");
        const auto& defaults=(!inspected && playing_) ? script.Properties() : script.PropertyDefaults(); auto& values=script.EditProperties();
        if (!defaults.empty() || !values.empty()) {
            ImGui::SeparatorText("Properties");
            for (const auto& entry : defaults) {
                if (!MatchesDetail(entry.first.c_str())) continue;
                auto saved=values.find(entry.first); const bool matching=saved!=values.end() && LuaPropertyTypesMatch(saved->second,entry.second);
                if(saved!=values.end() && !matching) continue; // shown as stale below
                ImGui::PushID(entry.first.c_str()); auto next=matching?saved->second:entry.second; bool changed=false;
                if(entry.second.index()==0 && next.index()==5) next=static_cast<double>(std::get<std::int64_t>(next));
                else if(entry.second.index()==5 && next.index()==0) next=static_cast<std::int64_t>(std::get<double>(next));
                if (auto* value=std::get_if<double>(&next)) changed=ImGui::InputDouble(entry.first.c_str(),value);
                else if (auto* value=std::get_if<std::int64_t>(&next)) changed=ImGui::InputScalar(entry.first.c_str(),ImGuiDataType_S64,value);
                else if (auto* value=std::get_if<bool>(&next)) changed=ImGui::Checkbox(entry.first.c_str(),value);
                else if (auto* value=std::get_if<std::string>(&next)) {
                    char buffer[4097]={}; const auto length=(std::min)(value->size(),sizeof(buffer)-1); std::memcpy(buffer,value->data(),length);
                    if (ImGui::InputText(entry.first.c_str(),buffer,sizeof(buffer))) { *value=buffer; changed=true; }
                }
                else if (auto* value=std::get_if<glm::vec3>(&next)) changed=EditorWidgets::DragFloatNLocked(script.ScriptPath().generic_u8string().c_str(),entry.first.c_str(),&value->x,3,.1f);
                else if (auto* value=std::get_if<glm::vec4>(&next)) changed=EditorWidgets::DragFloatNLocked(script.ScriptPath().generic_u8string().c_str(),entry.first.c_str(),&value->x,4,.01f,0.f,1.f,true);
                const bool scaleVector=std::holds_alternative<glm::vec3>(next) || std::holds_alternative<glm::vec4>(next);
                const auto gesture=scaleVector ? EditorWidgets::Vec3GestureId() : ImGui::GetItemID();
                if(changed) SetScriptOverride(script,entry.first,std::move(next),gesture);
                if(!(scaleVector ? EditorWidgets::Vec3Active() : ImGui::IsItemActive()) && scriptGestureId_==gesture && scriptGestureScript_==&script) { scriptGestureId_=0; scriptGestureScript_=nullptr; }
                if (matching) { ImGui::SameLine(); if (ImGui::SmallButton("Reset")) RemoveScriptOverride(script, entry.first); }
                ImGui::PopID();
            }
            std::string remove;
            for(const auto& entry:values) {
                auto def=defaults.find(entry.first); if(def!=defaults.end() && LuaPropertyTypesMatch(entry.second,def->second)) continue;
                ImGui::PushID(entry.first.c_str()); ImGui::TextDisabled("%s (stale)",entry.first.c_str()); ImGui::SameLine();
                if(ImGui::SmallButton("Remove")) remove=entry.first; ImGui::PopID();
            }
            if(!remove.empty()) RemoveScriptOverride(script,remove);
        }
    }
    if (MatchesDetail("Remove Component")) {
        ImGui::BeginDisabled(!script.defaultSubobjectName.empty());
        if (ImGui::Button("Remove Component")) RemoveEditorComponent(actor, &script);
        ImGui::EndDisabled();
        if (!script.defaultSubobjectName.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Constructor-created components cannot be removed.");
    }
}

bool EditorEngine::SetScriptOverride(UScriptComponent& script, const std::string& name, FLuaPropertyValue value, std::uint32_t gesture)
{
    auto candidate=script.Properties(); candidate[name]=std::move(value);
    try { (void)EncodeLuaProperties(candidate); }
    catch(const std::exception& e) { scriptValidation_=e.what(); return false; }
    const bool captured=gesture && scriptGestureId_==gesture && scriptGestureScript_==&script && scriptGestureRevision_==revision_;
    if (!captured && !TryPushUndo()) return false;
    if(gesture) { scriptGestureId_=gesture; scriptGestureScript_=&script; scriptGestureRevision_=revision_; }
    script.EditProperties()=std::move(candidate); scriptValidation_.clear(); return true;
}
bool EditorEngine::RemoveScriptOverride(UScriptComponent& script, const std::string& name)
{
    auto& values=script.EditProperties(); if(values.find(name)==values.end()) return false;
    bool valid=true; try { (void)EncodeLuaProperties(values); } catch (...) { valid=false; }
    if(valid) { if(!TryPushUndo()) return false; }
    else { redoStack_.clear(); redoRevisions_.clear(); revision_=nextRevision_++; }
    values.erase(name); scriptValidation_.clear(); return true;
}

void EditorEngine::DrawPostProcessVolumeDetails(FPostProcessVolumeProperties& volume)
{
    auto checkbox = [&](const char* label, bool& target) {
        bool next = target; bool changed = ImGui::Checkbox(label, &next);
        if (changed) { PushUndo(); target = next; }
    };
    auto number = [&](const char* label, float& target, float low, float high) {
        float next = target;
        bool changed = ImGui::DragFloat(label, &next, .02f, low, high);
        if (ImGui::IsItemActivated()) PushUndo();
        if (changed) target = std::clamp(next, low, high);
        return changed;
    };
    number("Priority", volume.Priority, -10000.f, 10000.f);
    number("Blend Radius", volume.BlendRadius, 0.f, 10000.f);
    number("Blend Weight", volume.BlendWeight, 0.f, 1.f);
    checkbox("Unbound", volume.bUnbound); checkbox("Enabled", volume.bEnabled);
    auto& pp = volume.Settings;
    auto overrideFloat = [&](const char* label, float& value, bool& overridden, float low, float high) {
        ImGui::PushID(label); checkbox("##override", overridden); ImGui::SameLine(); number(label, value, low, high); ImGui::PopID();
    };
    checkbox("Override Exposure Method", pp.bOverride_ExposureMethod);
    int method = static_cast<int>(pp.ExposureMethod); const char* methods[] = {"Manual", "Auto Histogram"};
    if (ImGui::Combo("Exposure Method", &method, methods, 2)) { PushUndo(); pp.ExposureMethod = static_cast<EExposureMethod>(method); }
    checkbox("Override Exposure Bias EV", pp.bOverride_ExposureBiasEV);
    float bias = pp.GetExposureBiasEV();
    bool biasChanged = ImGui::DragFloat("Exposure Bias EV", &bias, .02f, -16.f, 16.f);
    if (ImGui::IsItemActivated()) PushUndo();
    if (biasChanged) { const bool was = pp.bOverride_ExposureBiasEV; pp.SetExposureBiasEV(bias); pp.bOverride_ExposureBiasEV = was; }
#define PP_FLOAT(label, name, lo, hi) overrideFloat(label, pp.name, pp.bOverride_##name, lo, hi)
    PP_FLOAT("Min EV", AutoExposureMinEV, -16.f, 24.f); PP_FLOAT("Max EV", AutoExposureMaxEV, -16.f, 24.f);
    PP_FLOAT("Speed Up", SpeedUp, 0.f, 20.f); PP_FLOAT("Speed Down", SpeedDown, 0.f, 20.f);
    PP_FLOAT("Bloom Intensity", BloomIntensity, 0.f, 8.f); PP_FLOAT("Bloom Threshold", BloomThreshold, -1.f, 16.f);
    PP_FLOAT("Bloom Size", BloomSize, 0.f, 10.f); PP_FLOAT("Contrast", Contrast, 0.f, 4.f);
    PP_FLOAT("Saturation", Saturation, 0.f, 4.f); PP_FLOAT("Vignette Intensity", VignetteIntensity, 0.f, 1.f);
    PP_FLOAT("Vignette Radius", VignetteRadius, 0.f, 2.f);
#undef PP_FLOAT
    checkbox("Override FXAA", pp.bOverride_bFXAA); checkbox("FXAA", pp.bFXAA);
    checkbox("Override Filters", pp.bOverride_Filters);
    if (ImGui::Button("Add Filter")) { PushUndo(); pp.Filters.emplace_back(); pp.bOverride_Filters = true; }
    const char* names[] = {"Negative", "Grayscale", "Threshold", "Posterize", "Box Blur", "Gaussian Blur", "Median", "Sharpen", "Sobel Edge", "Emboss"};
    const char* locations[] = {"Before Tonemap", "After Tonemap"};
    for (size_t i = 0; i < pp.Filters.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Button("Remove Filter")) { PushUndo(); pp.Filters.erase(pp.Filters.begin() + i); pp.bOverride_Filters = true; ImGui::PopID(); break; }
        auto& f = pp.Filters[i]; int type = static_cast<int>(f.Type), location = static_cast<int>(f.Location);
        if (ImGui::Combo("Type", &type, names, 10)) { PushUndo(); f.Type = static_cast<EPostProcessFilter>(type); pp.bOverride_Filters = true; }
        if (ImGui::Combo("Location", &location, locations, 2)) { PushUndo(); f.Location = static_cast<EPostProcessLocation>(location); pp.bOverride_Filters = true; }
        const bool weightEdited = number("Weight", f.Weight, 0.f, 1.f);
        const bool paramsEdited = number("Parameters", f.Params, 0.f, 256.f);
        if (weightEdited || paramsEdited) pp.bOverride_Filters = true;
        ImGui::PopID();
    }
}

void EditorEngine::DrawAddComponentDetails(AActor& actor)
{
    if (ImGui::Button("+ Add Component")) ImGui::OpenPopup("AddComponent");
    if (ImGui::BeginPopup("AddComponent"))
    {
        if (!actor.physics && ImGui::MenuItem("Sphere Collision") && TryPushUndo())
        { auto* s = new USphereComponent(&actor); s->radius = 1.0f; actor.SetPhysics(s); detailComp_ = DetailCollision; detailSelectedComponent_=s; }
        if (!actor.physics && ImGui::MenuItem("Box Collision") && TryPushUndo())
        { auto* b = new UBoxComponent(&actor); b->halfExtents = glm::vec3(1.0f); actor.SetPhysics(b); detailComp_ = DetailCollision; detailSelectedComponent_=b; }
        if (actor.physics) ImGui::TextDisabled("(already has a collider)");
        if (ImGui::MenuItem("Post Process Component")) { PushUndo(); auto& c = actor.AddComponent<UPostProcessComponent>(); c.AttachTo(actor.physics ? static_cast<USceneComponent*>(actor.physics) : actor.RootComponent); }
        if (ImGui::MenuItem("Script Component"))
        {
            PushUndo();
            actor.AddComponent<UScriptComponent>();
            detailComp_ = static_cast<int>(DetailScriptBase + actor.Components().size() - 1);
            detailSelectedComponent_ = actor.Components().back().get();
            scriptValidation_.clear();
        }
        ImGui::Separator(); ImGui::TextDisabled("Game");
        const auto gameComponents = FComponentFactory::EntriesOwnedBy(gameModule_ ? gameModule_->Owner() : nullptr);
        if (gameComponents.empty()) ImGui::TextDisabled("(no game classes)");
        ImGui::PushID("Game");
        for (const auto& entry : gameComponents) if (ImGui::MenuItem(entry.displayName.c_str())) AttachGameComponent(actor, entry.typeName);
        ImGui::PopID();
        ImGui::EndPopup();
    }
}

bool EditorEngine::AttachGameComponent(AActor& actor, const std::string& typeName)
{
    std::unique_ptr<UActorComponent> component;
    try { component.reset(FComponentFactory::Create(typeName)); }
    catch (const std::exception& error) { cbStatus_ = "Could not create " + typeName + ": " + error.what(); std::fprintf(stderr, "[Editor] %s\n", cbStatus_.c_str()); return false; }
    catch (...) { cbStatus_ = "Could not create " + typeName + ": unknown exception"; std::fprintf(stderr, "[Editor] %s\n", cbStatus_.c_str()); return false; }
    if (!component) return false;
    std::string snapshot;
    try {
        snapshot=FWorldSerializer::Save(*editorWorld_); undoStack_.reserve(undoStack_.size()+1); undoRevisions_.reserve(undoRevisions_.size()+1);
        if(auto* scene=dynamic_cast<USceneComponent*>(component.get())) { auto* parent=actor.physics ? static_cast<USceneComponent*>(actor.physics) : actor.RootComponent; parent->ReserveChildAttachment(); scene->AttachTo(parent); }
        actor.AdoptComponent(component.get());
    } catch(const std::exception& e) { ReportSnapshotFailure("Add component",e.what()); return false; }
      catch(...) { ReportSnapshotFailure("Add component","unknown error"); return false; }
    component.release();
    PushUndoSnapshot(std::move(snapshot));
    return true;
}

void EditorEngine::DrawBuildLog()
{
    ImGui::SetNextWindowSize(ImVec2(620, 360), ImGuiCond_FirstUseEver);
    ImGuiWindowClass panelClass; panelClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoWindowMenuButton | ImGuiDockNodeFlags_NoCloseButton;
    ImGui::SetNextWindowClass(&panelClass);
    const char* title = buildMgr_.IsRunning() ? u8"\ue20a Build Log [Running]###BuildLog" :
        !moduleStatus_.empty() ? u8"\ue20a Build Log [FAIL]###BuildLog" :
        buildMgr_.Done() ? (buildMgr_.Succeeded() ? u8"\ue20a Build Log [OK]###BuildLog" : u8"\ue20a Build Log [FAIL]###BuildLog") : u8"\ue20a Build Log###BuildLog";
    if (ImGui::Begin(title, &showBuildLog_, ImGuiWindowFlags_NoFocusOnAppearing))
    {
        const char* status = buildMgr_.IsRunning() ? "Building..."
                           : !moduleStatus_.empty() ? "Module reload failed"
                           : buildMgr_.Done() ? (buildMgr_.Succeeded() ? "Succeeded" : "Failed")
                           : "Idle";
        const ImVec4 col = buildMgr_.IsRunning() ? ImVec4(0.88f, 0.78f, 0.25f, 1)
                         : !moduleStatus_.empty() ? ImVec4(0.90f, 0.35f, 0.30f, 1)
                         : (buildMgr_.Done() && buildMgr_.Succeeded()) ? ImVec4(0.30f, 0.78f, 0.42f, 1)
                         : (buildMgr_.Done()) ? ImVec4(0.90f, 0.35f, 0.30f, 1)
                                              : ImVec4(0.6f, 0.6f, 0.6f, 1);
        ImGui::TextColored(col, "Status: %s", status);
        ImGui::SameLine();
        ImGui::BeginDisabled(buildMgr_.IsRunning() || pendingPlayLaunch_);
        if (ImGui::SmallButton("Rebuild Engine")) BuildEngine();
        ImGui::EndDisabled();
        ImGui::Separator();

        ImGui::BeginChild("##buildout", ImVec2(0, 0), true, ImGuiWindowFlags_HorizontalScrollbar);
        for (const std::string& line : buildMgr_.Snapshot())
            ImGui::TextUnformatted(line.c_str());
        if (buildMgr_.IsRunning() && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f)
            ImGui::SetScrollHereY(1.0f);     // autoscroll while building
        ImGui::EndChild();
    }
    ImGui::End();
}

void EditorEngine::DrawOutputLog()
{
    if (!showOutputLog_) {
        outputLogSnapshot_.reset();
        return;
    }
    static bool build=true, lua=true, editor=true, info=true, warning=true, error=true;
    ImGui::SetNextWindowSize(ImVec2(700, 360), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Output Log", &showOutputLog_)) {
        ImGui::Checkbox("Build", &build); ImGui::SameLine(); ImGui::Checkbox("Lua", &lua); ImGui::SameLine(); ImGui::Checkbox("Editor", &editor);
        ImGui::SameLine(); ImGui::Checkbox("Info", &info); ImGui::SameLine(); ImGui::Checkbox("Warning", &warning); ImGui::SameLine(); ImGui::Checkbox("Error", &error);
        const bool copy = ImGui::Button("Copy");
        ImGui::SameLine(); if (ImGui::Button("Clear")) buildMgr_.Clear();
        const auto entries = buildMgr_.SnapshotEntries();
        const unsigned channels = unsigned(build) | (unsigned(lua) << 1) | (unsigned(editor) << 2);
        const unsigned severities = unsigned(info) | (unsigned(warning) << 1) | (unsigned(error) << 2);
        const unsigned filters = channels | (severities << 3);
        if (entries != outputLogSnapshot_ || filters != outputLogFilters_) {
            outputLogEntries_.clear();
            outputLogRowCount_ = 0;
            for (size_t i = 0; i < entries->size(); ++i) {
                const auto& entry = *(*entries)[i];
                if (!(channels & (1u << unsigned(entry.channel))) || !(severities & (1u << unsigned(entry.severity)))) continue;
                outputLogEntries_.push_back({i, outputLogRowCount_});
                outputLogRowCount_ += entry.rowCount;
            }
            outputLogSnapshot_ = entries;
            outputLogFilters_ = filters;
        }
        if (copy) {
            std::string text;
            for (const auto& visible : outputLogEntries_) {
                text += (*entries)[visible.entry]->text;
                text.push_back('\n');
            }
            ImGui::SetClipboardText(text.c_str());
        }
        ImGui::BeginChild("##outputLines", ImVec2(0,0), true, ImGuiWindowFlags_HorizontalScrollbar);
        const auto drawRow = [&](const BuildManager::LogEntry& entry, int row, const char* begin, const char* end) {
            if (entry.scriptPath.empty()) {
                if (begin == end) ImGui::Dummy(ImVec2(0.f, ImGui::GetTextLineHeight()));
                else ImGui::TextUnformatted(begin, end);
                return;
            }
            ImGui::PushID(row);
            const auto pos = ImGui::GetCursorScreenPos();
            const auto size = ImGui::CalcTextSize(begin, end);
            const bool clicked = ImGui::Selectable("##line", false, 0, ImVec2(size.x, ImGui::GetTextLineHeight()));
            ImGui::GetWindowDrawList()->AddText(pos, ImGui::GetColorU32(ImGuiCol_Text), begin, end);
            if (clicked) try {
                const auto relative = std::filesystem::u8path(entry.scriptPath).lexically_relative("Content");
                const auto file = ResolveEditorContentEntryForShell(contentDir_, relative);
                if (!file.empty()) EditScriptAtLine(file, entry.line, cbStatus_);
            } catch (const std::exception& e) { cbStatus_ = std::string("Could not open Lua log path: ") + e.what(); }
            ImGui::PopID();
        };
        ImGuiListClipper clipper;
        clipper.Begin(outputLogRowCount_, ImGui::GetTextLineHeightWithSpacing());
        while (clipper.Step()) {
            // Index entries by their first display row, then scan within only
            // the tracebacks intersecting the visible range.
            auto visible = std::upper_bound(outputLogEntries_.begin(), outputLogEntries_.end(), clipper.DisplayStart,
                [](int row, const FOutputLogEntry& item) { return row < item.firstRow; });
            for (--visible; visible != outputLogEntries_.end() && visible->firstRow < clipper.DisplayEnd; ++visible) {
                const auto& entry = *(*entries)[visible->entry];
                const int first = std::max(clipper.DisplayStart, visible->firstRow);
                const int last = std::min(clipper.DisplayEnd, visible->firstRow + entry.rowCount);
                size_t begin = 0;
                for (int row = visible->firstRow; row < first; ++row) begin = entry.text.find('\n', begin) + 1;
                for (int row = first; row < last; ++row) {
                    const auto lineEnd = entry.text.find('\n', begin);
                    const auto end = lineEnd == std::string::npos ? entry.text.size() : lineEnd;
                    drawRow(entry, row, entry.text.data() + begin, entry.text.data() + end);
                    begin = end + 1;
                }
            }
        }
        ImGui::EndChild();
    }
    ImGui::End();
    if (!showOutputLog_) outputLogSnapshot_.reset();
}

void EditorEngine::DrawKeyboardShortcuts()
{
    ImGui::SetNextWindowSize(ImVec2(500,400),ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Keyboard Shortcuts",&showKeyboardShortcuts_)) {
        ImGui::TextUnformatted("World: Ctrl+O Open, Ctrl+S Save, Ctrl+Shift+S Save As");
        ImGui::TextUnformatted("Edit: Ctrl+Z/Y Undo/Redo; Ctrl+X/C/V Cut/Copy/Paste");
        ImGui::TextUnformatted("Selection: Delete, Ctrl+D Duplicate, F2 Rename, F Focus");
        ImGui::TextUnformatted("Gizmo: W Move, E Rotate, R Scale");
        ImGui::TextUnformatted("Details vector fields: the L/U lock button controls proportions.");
        ImGui::TextUnformatted("Play: Alt+P Play; Shift+F5 Stop (Escape outside game viewport)");
        ImGui::TextUnformatted("Pause: Pause key; F10 Step one frame");
        ImGui::Separator();
        ImGui::TextWrapped("Editing shortcuts follow the focused panel and are suspended while typing or using a dialog.");
    }
    ImGui::End();
}

void EditorEngine::DrawNewCppClassDialog()
{
    static char name[128]="NewClass"; static int kind=0; static std::string error;
    if (newCppClassRequested_) { error.clear(); ImGui::OpenPopup("New C++ Class"); newCppClassRequested_=false; }
    if (!ImGui::BeginPopupModal("New C++ Class",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::InputText("Class name",name,sizeof(name));
    ImGui::RadioButton("Actor",&kind,0); ImGui::SameLine(); ImGui::RadioButton("Component",&kind,1);
    if (!error.empty()) ImGui::TextWrapped("%s",error.c_str());
    if (ImGui::Button("Create")) {
        try {
            const auto target=ResolvePlayTarget(FProcess::ExecutablePathWide());
            if (!target.buildFirst || target.solutionPath.empty()) error="No generated project solution is available.";
            else if (FActorFactory::Has(name) || FComponentFactory::Has(name)) error="A registered type already has this name.";
            else {
                std::filesystem::path header;
                if (CreateEditorCppClass(target.solutionPath.parent_path(),name,kind==1,header,error)) {
                    std::string launchStatus;
                    if (!OpenInVisualStudio(target.solutionPath,&header,launchStatus)) cbStatus_="Class created; Visual Studio open failed: " + launchStatus;
                    else cbStatus_="Class created. Build Game Module to load it.";
                    ImGui::CloseCurrentPopup();
                }
            }
        } catch (const std::exception& e) { error=e.what(); }
    }
    ImGui::SameLine(); if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void EditorEngine::DrawStatusBar(float x, float y, float w, float h)
{
    (void)x; (void)y; (void)w; (void)h;
    {
        ImGui::TextColored(playing_ ? ImVec4(0.88f, 0.55f, 0.20f, 1) : ImVec4(0.30f, 0.78f, 0.42f, 1),
                           playing_ ? "Play-In-Editor" : "Editor Mode");
        ImGui::SameLine(); ImGui::TextDisabled("|  Selected: %s",
            (selected_ >= 0 && selected_ < (int)actorNames_.size()) ? actorNames_[selected_].c_str() : "(none)");
        const FRenderFeatures features = ResolveRenderFeatures(activeRS().features, activeRS().shadingModel,
            playing_ ? std::optional<int>{} : std::optional<int>{EditorViewportShading()}, ActiveWorld().GetScene().renderOverrides).features;
        if (const auto* legacy = LegacyFeature(developerOverride_.ActiveOverride()))
        {
            ImGui::SameLine(); ImGui::TextDisabled("|  %s (Deprecated)", legacy->displayName.c_str());
        }
        else {
        ImGui::SameLine(); ImGui::TextDisabled("|  %s",
            DescribeRayTracingStatus(features, uiStats_).c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", uiStats_.backendReason.c_str());
        }
        ImGui::SameLine();
        ImGui::TextDisabled("| Build: %s", buildMgr_.IsRunning() ? "Running" : buildMgr_.Done() ? (buildMgr_.Succeeded() ? "OK" : "FAIL") : "Idle");
        if (!moduleStatus_.empty()) { ImGui::SameLine(); ImGui::TextColored(ImVec4(1.f,.35f,.25f,1.f), "%s", moduleStatus_.c_str()); }
        if (!cbStatus_.empty()) { ImGui::SameLine(); ImGui::TextUnformatted(cbStatus_.c_str()); }
        ImGui::SameLine(ImGui::GetWindowWidth() - 100);
        ImGui::TextDisabled("%.0f FPS", ImGui::GetIO().Framerate);
    }
}
void FEditorToolbar::Draw() { editor_.DrawToolbar(); }
void FEditorMenuBar::Draw() { editor_.DrawMenuBar(); }
void FEditorBottomTabs::Draw() { editor_.DrawBuildLog(); }
void FEditorStatusBar::Draw() { editor_.DrawStatusBar(0,0,0,0); }
void FEditorOutliner::Draw() { editor_.DrawOutliner(); }
void FEditorDetailsPanel::Draw() { editor_.DrawDetails(); }

namespace EditorWidgets {
bool IconButton(const char* glyph, const char* tooltip, bool active, bool enabled)
{
    ImGui::BeginDisabled(!enabled);
    if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.24f,.55f,1,1));
    const bool clicked = ImGui::Button(glyph, ImVec2(28,28));
    if (active) ImGui::PopStyleColor();
    ImGui::EndDisabled();
    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tooltip);
    return clicked;
}
bool Segmented(const char* id, const char* const* labels, int count, int* current, const bool* enabled)
{
    bool changed = false; ImGui::PushID(id);
    for (int i = 0; i < count; ++i) {
        if (i) ImGui::SameLine(0,0);
        ImGui::PushID(i); ImGui::BeginDisabled(enabled && !enabled[i]);
        const bool active = *current == i;
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.24f,.55f,1,1));
        if (ImGui::Button(labels[i], ImVec2(0,24))) { *current = i; changed = true; }
        if (active) ImGui::PopStyleColor();
        ImGui::EndDisabled(); ImGui::PopID();
    }
    ImGui::PopID(); return changed;
}
namespace { bool vec3Activated = false, vec3Deactivated = false, vec3Active = false; ImGuiID vec3GestureId = 0; }
bool Vec3Activated() { return vec3Activated; }
bool Vec3Deactivated() { return vec3Deactivated; }
ImGuiID Vec3GestureId() { return vec3GestureId; }
bool Vec3Active() { return vec3Active; }
bool DragFloatNLocked(const char* scope, const char* label, float* values, int count, float speed, float min, float max, bool color)
{
    vec3Activated=false; vec3Deactivated=false; vec3Active=false; vec3GestureId=0;
    const std::string identity=std::string(scope)+"/"+label;
    struct LockRow { std::string key; bool locked; };
    static std::unordered_map<std::string,LockRow> locks;
    static const auto path=[] { std::error_code ec; auto dir=std::filesystem::current_path(ec);
        return ec ? std::filesystem::path{} : dir / "Config/EditorSnap.ini"; }();
    auto found=locks.find(identity);
    if (found==locks.end()) {
        std::uint64_t hash=1469598103934665603ull; for (unsigned char c:identity) { hash^=c; hash*=1099511628211ull; }
        char key[24]; std::snprintf(key,sizeof(key),"%016llx",static_cast<unsigned long long>(hash));
        FIniFile ini; if (!path.empty()) ini.LoadFromFile("Config/EditorSnap.ini");
        found=locks.emplace(identity,LockRow{key,ini.GetBool("VectorLocks",key,false)}).first;
    }
    bool& locked=found->second.locked; bool changed=false;
    ImGui::PushID(label); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(label); ImGui::SameLine(120.f);
    const float width=std::max(18.f,(ImGui::GetContentRegionAvail().x-(color ? 72.f : 44.f)-4.f*(count-1))/count);
    struct Gesture { float original[4]; };
    static std::unordered_map<ImGuiID, Gesture> gestures;
    ImGuiLastItemData selected{}; bool haveSelected=false;
    for (int axis=0;axis<count;++axis) {
        if (axis) ImGui::SameLine(0,4); ImGui::PushID(axis); ImGui::SetNextItemWidth(width);
        float before[4]={}; for (int i=0;i<count;++i) before[i]=values[i];
        const bool part=ImGui::DragFloat("##value",&values[axis],speed,min,max,"%.3f", min<max ? ImGuiSliderFlags_AlwaysClamp : 0);
        const bool active=ImGui::IsItemActive(), activated=ImGui::IsItemActivated(), deactivated=ImGui::IsItemDeactivatedAfterEdit();
        const ImGuiID itemId=ImGui::GetItemID();
        if (activated) { Gesture gesture{}; for (int i=0;i<count;++i) gesture.original[i]=before[i]; gestures[itemId]=gesture; }
        if (part && locked) {
            auto gesture=gestures.find(itemId);
            const float next=values[axis];
            const float* baseline = gesture != gestures.end() ? gesture->second.original : before;
            std::copy(baseline, baseline + count, values);
            const float infinity = std::numeric_limits<float>::infinity();
            ApplyProportionalValues(values, count, axis, baseline[axis], next,
                min < max || color ? min : -infinity, min < max ? max : infinity);
        }
        if (part && !locked && (min<max || color)) for (int i=0;i<count;++i) {
            values[i]=std::max(min,values[i]); if (min<max) values[i]=std::min(max,values[i]);
        }
        if (!active) gestures.erase(itemId);
        changed|=part;
        vec3Active|=active; vec3Activated|=activated; vec3Deactivated|=deactivated;
        if (active || activated || deactivated || part) { selected=ImGui::GetCurrentContext()->LastItemData; haveSelected=true; vec3GestureId=ImGui::GetItemID(); }
        ImGui::PopID();
    }
    if (!haveSelected) selected=ImGui::GetCurrentContext()->LastItemData;
    if (color) {
        ImGui::SameLine(0,4);
        const ImVec4 preview(values[0],values[1],values[2],count==4 ? values[3] : 1.f);
        if (ImGui::ColorButton("##color",preview,ImGuiColorEditFlags_NoTooltip,ImVec2(20,20))) ImGui::OpenPopup("##picker");
        if (ImGui::BeginPopup("##picker")) {
            float picked[4]={values[0],values[1],values[2],count==4 ? values[3] : 1.f};
            const bool part=ImGui::ColorPicker4("##pickerValue",picked,ImGuiColorEditFlags_NoInputs | (count==3 ? ImGuiColorEditFlags_NoAlpha : 0) | (max==0.f ? ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float : 0));
            const bool active=ImGui::IsItemActive(), activated=ImGui::IsItemActivated(), deactivated=ImGui::IsItemDeactivatedAfterEdit();
            vec3Active|=active; vec3Activated|=activated; vec3Deactivated|=deactivated;
            if (active || activated || deactivated || part) { selected=ImGui::GetCurrentContext()->LastItemData; haveSelected=true; vec3GestureId=ImGui::GetItemID(); }
            if (part) {
                for (int axis=0;axis<count;++axis) values[axis]=min<max ? std::clamp(picked[axis],min,max) : std::max(min,picked[axis]);
                changed=true;
            }
            ImGui::EndPopup();
        }
    }
    ImGui::SameLine(0,4); if (locked) ImGui::PushStyleColor(ImGuiCol_Button,ImVec4(.24f,.55f,1,1));
    const bool toggled=ImGui::SmallButton(locked ? "L" : "U"); if (locked) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lock proportions");
    if (toggled) { locked=!locked; std::error_code ec; if (!path.empty()) std::filesystem::create_directories(path.parent_path(),ec);
        if (!ec && !path.empty()) { const auto& key=found->second.key; const std::wstring wideKey(key.begin(),key.end()); WritePrivateProfileStringW(L"VectorLocks",wideKey.c_str(),locked?L"1":L"0",path.c_str()); } }
    if (vec3Deactivated) selected.StatusFlags |= ImGuiItemStatusFlags_HasDeactivated | ImGuiItemStatusFlags_Deactivated;
    ImGui::PopID(); ImGui::GetCurrentContext()->LastItemData=selected;
    return changed;
}

bool FilterChip(const char* label, ImU32 color, bool* on)
{
    ImGui::PushID(label); ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,11.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, *on ? ImVec4(.12f,.25f,.42f,1) : ImVec4(.15f,.15f,.15f,1));
    const std::string text=std::string("  ")+label;
    const bool clicked=ImGui::Button(text.c_str(),ImVec2(0,22));
    const ImVec2 a=ImGui::GetItemRectMin();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(a.x+6,a.y+11),3,color);
    if(clicked) *on=!*on;
    ImGui::PopStyleColor(); ImGui::PopStyleVar(); ImGui::PopID(); return clicked;
}
bool AssetTile(const char* id, const char* name, const char* type, const char* icon, ImU32 color, bool selected)
{
    ImGui::PushID(id); const ImVec2 p=ImGui::GetCursorScreenPos();
    const bool clicked=ImGui::InvisibleButton("##tile",ImVec2(96,124));
    ImDrawList* draw=ImGui::GetWindowDrawList();
    draw->AddRectFilled(p,ImVec2(p.x+96,p.y+124), ImGui::IsItemHovered()?IM_COL32(46,46,46,255):IM_COL32(38,38,38,255),4);
    draw->AddRectFilled(p,ImVec2(p.x+96,p.y+80),IM_COL32(48,48,48,255),4);
    ImFont* font=ImGui::GetFont(); const ImVec2 iconSize=font->CalcTextSizeA(36.f,1e9f,0,icon);
    draw->AddText(font,36.f,ImVec2(p.x+(96-iconSize.x)*.5f,p.y+21),color,icon);
    draw->AddRectFilled(ImVec2(p.x,p.y+80),ImVec2(p.x+96,p.y+83),color);
    draw->PushClipRect(ImVec2(p.x+7,p.y+85),ImVec2(p.x+92,p.y+123),true);
    draw->AddText(font,11.f,ImVec2(p.x+7,p.y+87),IM_COL32(224,224,224,255),name);
    draw->AddText(font,10.f,ImVec2(p.x+7,p.y+106),IM_COL32(122,122,122,255),type);
    draw->PopClipRect(); if(selected) draw->AddRect(p,ImVec2(p.x+96,p.y+124),IM_COL32(61,139,255,255),4,0,2);
    ImGui::PopID(); return clicked;
}
bool TreeRow(const char* label, const char* icon, bool selected, bool leaf)
{
    ImGuiTreeNodeFlags flags=ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
    if(selected) flags|=ImGuiTreeNodeFlags_Selected;
    if(leaf) flags|=ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    const std::string text=std::string(icon)+" "+label;
    return ImGui::TreeNodeEx(text.c_str(),flags);
}
void SectionHeader(const char* label, const char* rightText, bool* open)
{
    if (open) ImGui::SetNextItemOpen(*open, ImGuiCond_Always);
    const bool expanded = ImGui::CollapsingHeader(label);
    if (open) *open = expanded;
    if (rightText && *rightText) { ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(rightText).x - 4)); ImGui::TextDisabled("%s", rightText); }
}
}

#endif // GAME_BUILD
