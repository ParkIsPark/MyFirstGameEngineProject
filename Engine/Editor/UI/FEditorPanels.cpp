#ifndef GAME_BUILD


#include "../EditorEngine.h"
#include "FEditorPanels.h"
#include "FEditorWidgets.h"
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
#include "AActor.h"
#include "ACamera.h"
#include "UScene.h"
#include "URay.h"
#include "UPrimitiveComponent.h"
#include "USphereComponent.h"
#include "UBoxComponent.h"
#include "UPhysicsWorld.h"
#include "ALight.h"
#include "PointLightComponent.h"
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
#include <cctype>
#include <cmath>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <functional>
#include <set>
#include <unordered_set>
#include "stb_image.h"          // declaration only; impl lives in USkyHDRI.cpp
namespace { int gEditorViewportShading = 2; }
int EditorViewportShading() { return gEditorViewportShading; }
void SetEditorViewportShading(int value) {
    gEditorViewportShading = std::clamp(value,0,2);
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
        gEditorViewportShading=std::clamp(ini.GetInt("Viewport","ShadingModel",2),0,2);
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
    if (dynamic_cast<const ALight*>(actor)) return dynamic_cast<const EnvironmentLightComponent*>(static_cast<const ALight*>(actor)->lightComp) ? "Environment Light" : "Point Light";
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
const char* kBackends[] = { "Auto", "Compatible", "Compute" };
int BackendIndex(ERayTracingBackend b) { return b == ERayTracingBackend::CompatibleGL33 ? 1 : b == ERayTracingBackend::ComputeGL43 ? 2 : 0; }
ERayTracingBackend BackendFromIndex(int i) { return i == 1 ? ERayTracingBackend::CompatibleGL33 : i == 2 ? ERayTracingBackend::ComputeGL43 : ERayTracingBackend::Auto; }
}
void EditorEngine::DrawMenuBar()
{
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 7));
    if (!ImGui::BeginMainMenuBar()) { ImGui::PopStyleVar(); return; }
    if (ImGui::BeginMenu("File"))
    {
        if (ImGui::MenuItem("New World")) NewWorld();
        if (ImGui::MenuItem("Save World", "Ctrl+S")) SaveWorld();
        if (ImGui::BeginMenu("Open World"))
        {
            bool any = false;
            for (const FEditorContentAsset& e : content_)
                if (e.category == "World")
                { const std::string label = e.relativePath.generic_u8string();
                  any = true; if (ImGui::MenuItem(label.c_str(), nullptr, false, e.codePageSupported)) { std::string path; if (EditorLegacyPathFromUtf8(ResolveEditorContentPath(contentDir_, e).generic_u8string(), path)) LoadWorld(path); }
                  if (!e.codePageSupported && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("code page unsupported name"); }
            if (!any) ImGui::TextDisabled("(no .world in Content/)");
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Project Settings...")) showProjectSettings_ = true;
        if (ImGui::MenuItem("Developer Settings...")) showDeveloperSettings_ = true;
        ImGui::Separator();
        if (ImGui::MenuItem("Quit")) glfwSetWindowShouldClose(window_, GLFW_TRUE);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit"))
    {
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !undoStack_.empty())) Undo();
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !redoStack_.empty())) Redo();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Window"))
    {
        ImGui::MenuItem("Build Log", nullptr, &showBuildLog_);
        ImGui::MenuItem("Render Settings", nullptr, &showRenderSettings_);
        ImGui::MenuItem("Developer Settings", nullptr, &showDeveloperSettings_);
        ImGui::MenuItem("ImGui Demo", nullptr, &showDemo_);
        if (ImGui::MenuItem("Reset Layout")) { resetLayout_ = true; showBuildLog_ = true; }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Build"))
    {
        if (ImGui::MenuItem("Build Engine", nullptr, false, !buildMgr_.IsRunning()))
        { buildMgr_.Start("Engine.sln", "Debug", "Engine"); showBuildLog_ = true; }
        if (ImGui::MenuItem("Build Log", nullptr, showBuildLog_)) showBuildLog_ = !showBuildLog_;
        ImGui::EndMenu();
    }

    bool openAbout = false;
    if (ImGui::BeginMenu("Help")) {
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
        if (ImGui::MenuItem("Point Light")) AddActor("Light", "PointLight");
        if (ImGui::MenuItem("Env Light")) AddActor("EnvLight", "EnvLight");
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();
    const char* gizmos[] = { u8"\ue121", u8"\ue149", u8"\ue2ec" };
    const char* tips[] = { "Move", "Rotate", "Scale" };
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
    ImGui::BeginDisabled(playing_);
    if (ImGui::Button("Play", ImVec2(55,28))) OnPlay();
    ImGui::EndDisabled();
    ImGui::PopStyleColor();
    ImGui::SameLine();
    const bool paused = playing_ && pieWorld_ && pieWorld_->IsPaused();
    if (paused) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.24f,.55f,1,1));
    if (icon(u8"\ue12e", paused ? "Resume" : "Pause", playing_ && pieWorld_)) pieWorld_->SetPaused(!pieWorld_->IsPaused());
    if (paused) ImGui::PopStyleColor();
    ImGui::SameLine(); if (icon(u8"\ue167", "Stop", playing_)) OnStop();
    ImGui::SameLine(); if (icon(u8"\ue426", "Play in Window", !playing_)) LaunchGameProcess();
    auto& worldOverrides = editorWorld_->GetScene().renderOverrides;
    ImGui::SameLine(); ImGui::TextDisabled(worldOverrides.shadingModel ? "Shading *" : "Shading");
    if(worldOverrides.shadingModel && ImGui::IsItemHovered()) ImGui::SetTooltip("World shading override is active");
    int sm = EditorViewportShading();
    FRenderQuality toolbarProfile = FRenderQualityCVars::Read("Editor");
    const char* models[] = { "Flat", "Gouraud", "Phong", "PBR" };
    for (int i=0; i<4; ++i) {
        ImGui::SameLine(0, 0); ImGui::BeginDisabled(i == 3);
        const bool selected = sm == i;
        if (selected) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.24f,.55f,1,1));
        if (ImGui::Button(models[i], ImVec2(0,28))) { sm = i; SetEditorViewportShading(i); }
        if (selected) ImGui::PopStyleColor();
        ImGui::EndDisabled();
        if (i == 3 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Not implemented yet");
    }
    FRenderFeatures features = toolbarProfile.features;
    features.shadows = worldOverrides.shadows.value_or(features.shadows);
    features.rayTracing = worldOverrides.rayTracing.value_or(features.rayTracing);
    features.rayTracedShadows = worldOverrides.rayTracedShadows.value_or(features.rayTracedShadows);
    features.rayTracedGI = worldOverrides.rayTracedGI.value_or(features.rayTracedGI);
    features.rayTracedReflections = worldOverrides.rayTracedReflections.value_or(features.rayTracedReflections);
    features.rayTracedTranslucency = worldOverrides.rayTracedTranslucency.value_or(features.rayTracedTranslucency);
    features.rayTracingBackend = worldOverrides.rayTracingBackend.value_or(features.rayTracingBackend);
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
        worldOverrides.rayTracedTranslucency.has_value() || worldOverrides.rayTracingBackend.has_value();
    char rtLabel[80]; std::snprintf(rtLabel, sizeof(rtLabel), "Ray Tracing%s \xc2\xb7 %s", rtOverride ? " *" : "", features.rayTracing ? kBackends[BackendIndex(features.rayTracingBackend)] : "Off");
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
        ImGui::TextDisabled("Backend"); ImGui::SameLine();
        int backend = BackendIndex(features.rayTracingBackend);
        ImGui::BeginDisabled(playing_ && worldOverrides.rayTracingBackend.has_value());
        const bool backendChanged=EditorWidgets::Segmented("RTBackend", kBackends, 3, &backend);
        ImGui::EndDisabled();
        if (backendChanged) {
            if(worldOverrides.rayTracingBackend) { PushUndo(); worldOverrides.rayTracingBackend=BackendFromIndex(backend); }
            else { toolbarProfile.features.rayTracingBackend=BackendFromIndex(backend); FRenderQualityCVars::Write("Editor",toolbarProfile); SaveRenderSettings(); }
        }
        if(worldOverrides.rayTracingBackend && ImGui::IsItemHovered()) ImGui::SetTooltip("World override active");
        ImGui::EndDisabled(); ImGui::EndDisabled();
        ImGui::Separator(); if (ImGui::MenuItem("Render Settings...")) showRenderSettings_ = true;
        ImGui::EndPopup();
    }
    ImGui::SameLine(); if (icon(u8"\ue154", "Render Settings")) showRenderSettings_ = true;
}

bool FEditorOutliner::IsActorHidden(const AActor* actor) { return gHiddenActors.count(actor) != 0; }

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
        if (ImGui::MenuItem("Point Light")) AddActor("Light", "PointLight");
        if (ImGui::MenuItem("Env Light")) AddActor("EnvLight", "EnvLight");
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
    int toDelete=-1; AActor* reparentChild=nullptr; AActor* reparentParent=nullptr; bool doReparent=false;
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
            ImGui::GetWindowDrawList()->AddText(ImVec2(rowMin.x+ImGui::GetTreeNodeToLabelSpacing(),rowMin.y+ImGui::GetStyle().FramePadding.y),ImGui::GetColorU32(ActorIconColor(actor)),ActorGlyph(actor));
            if(ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen() && ImGui::GetIO().MousePos.x<labelRight) selected_=idx;
            if(ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) FocusActor(idx);
            if(!playing_ && ImGui::BeginDragDropSource()) { ImGui::SetDragDropPayload("OUTLINER_ACTOR",&actor,sizeof(actor)); ImGui::TextUnformatted(actorNames_[idx].c_str()); ImGui::EndDragDropSource(); }
            if(!playing_ && ImGui::BeginDragDropTarget()) { if(const ImGuiPayload* pl=ImGui::AcceptDragDropPayload("OUTLINER_ACTOR")) { reparentChild=*(AActor**)pl->Data; reparentParent=actor; doReparent=true; } ImGui::EndDragDropTarget(); }
            if(!playing_ && ImGui::BeginPopupContextItem()) {
                selected_=idx; if(ImGui::IsWindowAppearing()) std::snprintf(cbBuf_,sizeof(cbBuf_),"%s",actorNames_[idx].c_str());
                if(ImGui::InputText("Name",cbBuf_,sizeof(cbBuf_),ImGuiInputTextFlags_EnterReturnsTrue)) { PushUndo(); actorNames_[idx]=cbBuf_; actor->name=cbBuf_; ImGui::CloseCurrentPopup(); }
                if(actor->RootComponent->attachParent && ImGui::MenuItem("Unparent")) { reparentChild=actor; reparentParent=nullptr; doReparent=true; }
                if(ImGui::MenuItem("Delete")) toDelete=idx; ImGui::EndPopup();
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
        if(!playing_ && ImGui::BeginDragDropTarget()) { if(const ImGuiPayload* pl=ImGui::AcceptDragDropPayload("OUTLINER_ACTOR")) { reparentChild=*(AActor**)pl->Data; reparentParent=nullptr; doReparent=true; } ImGui::EndDragDropTarget(); }
        ImGui::TableSetColumnIndex(1); ImGui::TextColored(ImVec4(.478f,.478f,.478f,1),"World");
        if(worldOpen) { for(AActor* actor:actors) if(actor && actor->RootComponent && !actor->RootComponent->attachParent) drawNode(actor); ImGui::TreePop(); }
        ImGui::EndTable();
    }
    ImGui::Dummy(ImVec2(-1,std::max(20.0f,ImGui::GetContentRegionAvail().y)));
    if(!playing_ && ImGui::BeginDragDropTarget()) { if(const ImGuiPayload* pl=ImGui::AcceptDragDropPayload("OUTLINER_ACTOR")) { reparentChild=*(AActor**)pl->Data; reparentParent=nullptr; doReparent=true; } ImGui::EndDragDropTarget(); }
    ImGui::EndChild();
    ImGui::TextColored(ImVec4(.478f,.478f,.478f,1),"%s actors  \xc2\xb7  %d selected",FormatCount(actors.size()).c_str(),selected_>=0 && selected_<(int)actors.size()?1:0);
    if(doReparent && reparentChild) SetActorParent(reparentChild,reparentParent);
    if(toDelete>=0) DeleteActorAt(toDelete);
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
    if(detailsDisplayedActor_!=a) { detailsDisplayedActor_=a; scriptValidation_.clear(); }
    if(!a) { detailsNameActor_=nullptr; detailsNameEditing_=false; ImGui::TextDisabled("Select an actor in the World Outliner."); return; }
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
    bool lightInRootChain=false;
    if(light && light->lightComp) for(USceneComponent* node=light->lightComp; node && node->GetOwner()==a; node=node->attachParent)
        if(node==a->RootComponent) { lightInRootChain=true; break; }
    std::function<void(USceneComponent*)> drawComponent=[&](USceneComponent* component) {
        if(!component || component->GetOwner()!=a) return;
        const bool isLight=light && component==light->lightComp;
        int kind=isLight?DetailLight:component==a->RootComponent?DetailActor:component==a->mesh?DetailMesh:component==a->physics?DetailCollision:DetailActor;
        bool children=false; for(USceneComponent* child:component->children) if(child && child->GetOwner()==a) { children=true; break; }
        ImGui::PushID(component);
        ImGuiTreeNodeFlags flags=ImGuiTreeNodeFlags_OpenOnArrow|ImGuiTreeNodeFlags_SpanAvailWidth|ImGuiTreeNodeFlags_DefaultOpen;
        if(detailComp_==kind) flags|=ImGuiTreeNodeFlags_Selected;
        if(!children) flags|=ImGuiTreeNodeFlags_Leaf|ImGuiTreeNodeFlags_NoTreePushOnOpen;
        const char* glyph=isLight ? (dynamic_cast<EnvironmentLightComponent*>(light->lightComp)?u8"\ue178":u8"\ue1c2") : component==a->mesh?u8"\ue061":component==a->physics?u8"\ue1cb":u8"\ue1db";
        const std::string label=std::string(glyph)+" "+(component->name.empty()?std::string(component->TypeName()):component->name)+(component==a->RootComponent?" (Root)":"");
        const bool open=ImGui::TreeNodeEx(label.c_str(),flags);
        if(ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) detailComp_=kind;
        if(open && children) { for(USceneComponent* child:component->children) drawComponent(child); ImGui::TreePop(); }
        ImGui::PopID();
    };
    drawComponent(a->RootComponent);
    if(light && light->lightComp && !lightInRootChain && ImGui::Selectable(u8"   \ue1c2 Light",detailComp_==DetailLight)) detailComp_=DetailLight;
    for(size_t i=0;i<a->Components().size();++i) {
        auto* script=dynamic_cast<UScriptComponent*>(a->Components()[i].get()); if(!script) continue;
        ImGui::PushID((int)i); const std::string label=std::string(u8"   \ue0c3 ")+(script->ScriptPath().empty()?"Unassigned":script->ScriptPath().filename().u8string());
        if(ImGui::Selectable(label.c_str(),detailComp_==DetailScriptBase+(int)i)) { detailComp_=DetailScriptBase+(int)i; scriptValidation_.clear(); }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::SetNextItemWidth(-1);
    if(ImGui::InputTextWithHint("##propertySearch",u8"\ue151 Search properties...",gDetailsFilter.InputBuf,IM_ARRAYSIZE(gDetailsFilter.InputBuf))) gDetailsFilter.Build();
    gFilteringDetails=true;
    static bool transformOpen=true, physicsOpen=true, lightOpen=true;
    EditorWidgets::SectionHeader(u8"\ue1db Transform",a->RootComponent->attachParent?"local":"",&transformOpen);
    if(transformOpen) { ImGui::BeginDisabled(playing_); ImGui::PushID("actorTransform"); DrawActorTransformDetails(*a); ImGui::PopID(); ImGui::EndDisabled(); }
    if(a->mesh) { ImGui::PushID("mesh"); DrawMeshDetails(*a->mesh); ImGui::PopID(); if(shapePreviewTarget_) detailComp_=DetailMesh; }
    if(a->physics) {
        const char* info=a->physics->bSimulate?"Simulating":a->physics->GetShape()==EShape::Sphere?"Sphere":"Box";
        EditorWidgets::SectionHeader(u8"\ue1cb Physics",info,&physicsOpen);
        if(physicsOpen) { ImGui::BeginDisabled(playing_); ImGui::PushID("physics"); DrawCollisionDetails(*a->physics); ImGui::PopID(); ImGui::EndDisabled(); }
    }
    if(light && light->lightComp) {
        EditorWidgets::SectionHeader(u8"\ue1c2 Light",dynamic_cast<EnvironmentLightComponent*>(light->lightComp)?"Environment":"Point",&lightOpen);
        if(lightOpen) { ImGui::BeginDisabled(playing_); ImGui::PushID("light"); DrawLightDetails(*light); ImGui::PopID(); ImGui::EndDisabled(); }
    }
    for(size_t i=0;i<a->Components().size();++i) {
        auto* script=dynamic_cast<UScriptComponent*>(a->Components()[i].get()); if(!script) continue;
        ImGui::PushID((int)i); const std::string title=std::string(u8"\ue0c3 Script ")+std::to_string(i);
        const bool open=ImGui::CollapsingHeader(title.c_str(),ImGuiTreeNodeFlags_DefaultOpen);
        if(ImGui::IsItemClicked() && detailComp_!=DetailScriptBase+(int)i) { detailComp_=DetailScriptBase+(int)i; scriptValidation_.clear(); }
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
    gFilteringDetails=false;
}

void EditorEngine::DrawActorTransformDetails(AActor& actor)
{
    glm::vec3 loc=actor.RootComponent->relLocation;
    if(MatchesDetail("Location Position")) { const bool changed=EditorWidgets::Vec3Row("Location",&loc.x,.05f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) actor.SetActorLocation(loc); }
    glm::vec3 rot=actor.GetActorRotation();
    if(MatchesDetail("Rotation")) { const bool changed=EditorWidgets::Vec3Row("Rotation",&rot.x,1.f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) actor.SetActorRotation(rot); }
    glm::vec3 scl=actor.GetActorScale();
    if(MatchesDetail("Scale")) { const bool changed=EditorWidgets::Vec3Row("Scale",&scl.x,.05f,.01f,100.f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) actor.SetActorScale(scl); }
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
    if (MatchesDetail("Refraction")) track(ImGui::DragFloat("Refraction", &edited.refraction, 0.01f, 1.0f, 2.42f, "%.2f"));
    if (MatchesDetail("Transmittance Color")) track(ImGui::ColorEdit3("Transmittance Color", &edited.transmittanceColor.x));
    if (MatchesDetail("Transmittance Distance")) track(ImGui::DragFloat("Transmittance Distance", &edited.transmittanceDistance,
                           0.05f, 0.0001f, 10000.0f, "%.3f"));
    if (MatchesDetail("Cast Ray Traced Shadows")) track(ImGui::Checkbox("Cast Ray Traced Shadows", &edited.castRayTracedShadows));
    ImGui::EndDisabled();
    if (edited.blendMode == EMaterialBlendMode::Translucent)
    {
        const FRenderFeatures features = ResolveRenderFeatures(activeRS().features, activeRS().shadingModel,
            playing_ ? std::optional<int>{} : std::optional<int>{EditorViewportShading()}, ActiveWorld().GetScene().renderOverrides).features;
        const bool available = features.rayTracing && features.rayTracedTranslucency &&
            uiStats_.activeRayBackend != ERayTracingBackend::Auto;
        if (!available && MatchesDetail("Ray-traced translucency"))
            ImGui::TextColored(ImVec4(0.88f, 0.66f, 0.35f, 1.0f),
                "Ray-traced translucency unavailable: using safe opaque/local fallback.");
    }

    if (MatchesDetail("Diffuse")) track(ImGui::ColorEdit3("Diffuse",   &edited.kd.x));
    if (MatchesDetail("Specular")) track(ImGui::ColorEdit3("Specular",  &edited.ks.x));
    if (MatchesDetail("Shininess")) track(ImGui::DragFloat ("Shininess", &edited.shininess, 1.0f, 0.0f, 256.0f));
    float mir = glm::max(edited.km.x, glm::max(edited.km.y, edited.km.z));
    bool mirrorChanged = false;
    if (MatchesDetail("Legacy Mirror")) { mirrorChanged = ImGui::SliderFloat("Legacy Mirror", &mir, 0.0f, 1.0f); track(mirrorChanged); }
    if (mirrorChanged) edited.km = glm::vec3(mir);
    if (MatchesDetail("Legacy Mirror")) ImGui::TextDisabled("Legacy control; future PBR migration uses Metallic/Roughness.");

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
    if (ImGui::IsItemClicked())
    {
        std::string p = FFileDialog::OpenAsset();
        if (!p.empty()) { edited.diffuseTexPath = CopyToContent(p); reloadTexture = true; content_.clear(); ScanContent(); ch = true; }
    }
    if (!edited.diffuseTexPath.empty() && ImGui::SmallButton("Clear Texture"))
    { edited.diffuseTexPath.clear(); reloadTexture = true; ch = true; }

    }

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
    if(!gDetailsFilter.IsActive()) ImGui::SeparatorText("Mesh Component");
    const std::string ref = mc.meshRef.empty()
        ? (mc.mesh ? "(in-memory mesh)" : "(none)") : mc.meshRef;
    if(MatchesDetail("Mesh Asset")) ImGui::Text("Mesh: %s", ref.c_str());
    if (mc.mesh && MatchesDetail("Triangles")) ImGui::Text("Triangles: %s", FormatCount(static_cast<size_t>(mc.mesh->triangleCount())).c_str());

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
            else if (kind == "Cube" && MatchesDetail("Half extents")) track(ImGui::DragFloat3("Half extents", &cube.x, 0.02f, 0.05f, 100.0f));
            else if (kind == "Plane" && MatchesDetail("Mesh size")) track(ImGui::DragFloat2("Mesh size", &plane.x, 0.02f, 0.05f, 100.0f));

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
    if(MatchesDetail("Position Location")) { const bool changed=EditorWidgets::Vec3Row("Position",&mloc.x,.05f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) mc.SetRelativeLocation(mloc); }
    glm::vec3 mrot=mc.relRotation;
    if(MatchesDetail("Rotation")) { const bool changed=EditorWidgets::Vec3Row("Rotation",&mrot.x,1.f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) mc.SetRelativeRotation(mrot); }
    glm::vec3 mscl=mc.relScale;
    if(MatchesDetail("Scale")) { const bool changed=EditorWidgets::Vec3Row("Scale",&mscl.x,.05f,.01f,100.f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) mc.SetRelativeScale(mscl); }

    if(MatchesDetail("Mesh Asset")) {
    ImGui::Button(mc.mesh ? "Replace Mesh  (drop asset / click)"
                           : "Assign Mesh  (drop asset / click)", ImVec2(-1, 0));
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_MESH"))
        {
            std::string p;
            if (EditorLegacyPathFromUtf8((const char*)pl->Data, p)) {
                p = CopyToContent(p);
                if (UMesh* nm = LoadMeshFile(p))
                { PushUndo(); mc.mesh = nm; mc.meshRef = p; mc.MarkRenderStateDirty(); content_.clear(); ScanContent(); }
            }
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::IsItemClicked())
    {
        std::string p = FFileDialog::OpenAsset();
        if (!p.empty())
        {
            p = CopyToContent(p);
            if (UMesh* nm = LoadMeshFile(p))
            { PushUndo(); mc.mesh = nm; mc.meshRef = p; mc.MarkRenderStateDirty(); content_.clear(); ScanContent(); }
        }
    }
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
            ImGui::SameLine(); if (ImGui::SmallButton("Edit")) { matEditPath_ = mc.materialRef; showMatEditor_ = true; }
            ImGui::SameLine(); if (ImGui::SmallButton("Clear"))
            { PushUndo(); mc.materialRef.clear(); mc.sharedMaterial = nullptr; mc.MarkRenderStateDirty(); }
        }

        }
        // Per-instance texture repeat (this object only, not the shared material).
        if(MatchesDetail("Texture Tiling")) {
        glm::vec2 tiling = mc.uvTiling;
        if (ImGui::DragFloat2("Texture Tiling", &tiling.x, 0.05f, 0.01f, 256.0f))
        { mc.uvTiling = tiling; mc.MarkRenderStateDirty(); }
        SnapshotDetailsEditStart();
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
    if(MatchesDetail("Position Location")) { const bool changed=EditorWidgets::Vec3Row("Position",&off.x,.05f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) phys.SetRelativeLocation(off); }
    glm::vec3 rot=phys.relRotation;
    if(MatchesDetail("Rotation")) { const bool changed=EditorWidgets::Vec3Row("Rotation",&rot.x,1.f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) phys.SetRelativeRotation(rot); }
    glm::vec3 scale=phys.relScale;
    if(MatchesDetail("Scale")) { const bool changed=EditorWidgets::Vec3Row("Scale",&scale.x,.05f,.01f,1000.f); if(EditorWidgets::Vec3Activated()) PushUndo(); if(changed) phys.SetRelativeScale(scale); }
    if(phys.GetShape()==EShape::Sphere && MatchesDetail("Radius")) { ImGui::DragFloat("Radius (size)",&static_cast<USphereComponent*>(&phys)->radius,.05f,.01f,1000.f); SnapshotDetailsEditStart(); }
    else if(phys.GetShape()==EShape::Box && MatchesDetail("Half Extents")) { ImGui::DragFloat3("Half Extents (size)",&static_cast<UBoxComponent*>(&phys)->halfExtents.x,.05f,.01f,1000.f); SnapshotDetailsEditStart(); }
    bool simulate=phys.bSimulate;
    if(MatchesDetail("Simulate Physics")) { if(ImGui::Checkbox("Simulate Physics",&simulate)) { PushUndo(); phys.bSimulate=simulate; } }
    ImGui::BeginDisabled(!phys.bSimulate);
    if(MatchesDetail("Mass")) { ImGui::DragFloat("Mass",&phys.mass,.1f,0.f,100.f); SnapshotDetailsEditStart(); }
    if(MatchesDetail("Restitution")) { ImGui::DragFloat("Restitution",&phys.restitution,.01f,0.f,1.f); SnapshotDetailsEditStart(); }
    if(MatchesDetail("Friction")) { ImGui::DragFloat("Friction",&phys.friction,.01f,0.f,1.f); SnapshotDetailsEditStart(); }
    bool gravity=phys.bAffectedByGravity;
    if(MatchesDetail("Affected by Gravity")) { if(ImGui::Checkbox("Affected by Gravity",&gravity)) { PushUndo(); phys.bAffectedByGravity=gravity; } }
    ImGui::EndDisabled();
}

void EditorEngine::DrawLightDetails(ALight& light)
{
    LightComponent* lc = light.lightComp;
    if(!gDetailsFilter.IsActive()) {
        if (dynamic_cast<EnvironmentLightComponent*>(lc)) ImGui::SeparatorText("Environment Light (GI)");
        else ImGui::SeparatorText("Point Light");
    }
    if(MatchesDetail("Light Color")) { ImGui::ColorEdit3("Light Color", &lc->LightColor.x); SnapshotDetailsEditStart(); }
    if(MatchesDetail("Intensity")) { ImGui::DragFloat3("Intensity", &lc->LightIntensity.x, .05f, 0.f, 50.f); SnapshotDetailsEditStart(); }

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
        if (ImGui::IsItemClicked())
        {
            std::string p = FFileDialog::OpenAsset();
            if (!p.empty()) { FlushRenderingCommands(); PushUndo(); el->skyTexPath = CopyToContent(p); content_.clear(); ScanContent(); }
        }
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
        if(MatchesDetail("Sky Horizon")) { ImGui::ColorEdit3("Sky Horizon", &el->horizonColor.x); SnapshotDetailsEditStart(); }
        if(MatchesDetail("Sky Zenith")) { ImGui::ColorEdit3("Sky Zenith", &el->zenithColor.x); SnapshotDetailsEditStart(); }
        if(MatchesDetail("Sky Exponent")) { ImGui::DragFloat("Sky Exponent", &el->skyExp, .02f, .05f, 8.f); SnapshotDetailsEditStart(); }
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
        const auto result = AssignEditorLuaScript(script, selected, contentDir_, [&] { PushUndo(); });
        scriptValidation_ = result.validationMessage;
        if (result.succeeded) { content_.clear(); ScanContent(); }
    };

    ImGui::Button(script.ScriptPath().empty()
        ? "Assign Script  (drop / choose)" : "Change Script  (drop / choose)", ImVec2(-1, 0));
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_LUA")) {
            const char* utf8 = static_cast<const char*>(payload->Data);
            std::string legacy;
            if (EditorLegacyPathFromUtf8(utf8, legacy)) assign(std::filesystem::u8path(utf8));
            else scriptValidation_ = "code page unsupported name";
        }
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
            if (entry.category == "Script")
            {
                any = true;
                const std::string label = entry.relativePath.generic_u8string();
                if (ImGui::MenuItem(label.c_str(), nullptr, false, entry.codePageSupported))
                    pickedScript = SelectEditorScriptAsset(contentDir_, content_, assetIndex);
                if (!entry.codePageSupported && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("code page unsupported name");
            }
        }
        if (!any) ImGui::TextDisabled("(no .lua files beneath Content/Scripts)");
        ImGui::EndPopup();
    }
    // Assignment refreshes content_; do it only after iteration has ended so
    // the popup never retains an invalidated vector reference/iterator.
    if (!pickedScript.empty()) assign(pickedScript);

    if (ImGui::Button("Import External .lua..."))
    {
        const std::string selected = FFileDialog::OpenLuaScript();
        if (!selected.empty()) assign(selected);
    }
    if (!script.ScriptPath().empty())
    {
        ImGui::SameLine();
        if (ImGui::Button("Clear"))
        { PushUndo(); script.ClearScriptPath(); scriptValidation_.clear(); }
    }
    }
    if (MatchesDetail("Remove Component") && ImGui::Button("Remove Component"))
    {
        PushUndo();
        if (actor.RemoveNonSpatialComponent(&script))
        { detailComp_ = DetailActor; scriptValidation_.clear(); }
    }
}

void EditorEngine::DrawAddComponentDetails(AActor& actor)
{
    if (ImGui::Button("+ Add Component")) ImGui::OpenPopup("AddComponent");
    if (ImGui::BeginPopup("AddComponent"))
    {
        if (!actor.physics && ImGui::MenuItem("Sphere Collision"))
        { PushUndo(); auto* s = new USphereComponent(&actor); s->radius = 1.0f; actor.SetPhysics(s); detailComp_ = DetailCollision; }
        if (!actor.physics && ImGui::MenuItem("Box Collision"))
        { PushUndo(); auto* b = new UBoxComponent(&actor); b->halfExtents = glm::vec3(1.0f); actor.SetPhysics(b); detailComp_ = DetailCollision; }
        if (actor.physics) ImGui::TextDisabled("(already has a collider)");
        if (ImGui::MenuItem("Script Component"))
        {
            PushUndo();
            actor.AddComponent<UScriptComponent>();
            detailComp_ = static_cast<int>(DetailScriptBase + actor.Components().size() - 1);
            scriptValidation_.clear();
        }
        ImGui::EndPopup();
    }
}

void EditorEngine::DrawContentBrowser()
{
    namespace fs = std::filesystem;
    const char* tabs[] = { "All", "World", "Mesh", "Material", "Texture", "Script" };
    static std::string folder;
    static ImGuiTextFilter search;
    static std::string selectedAsset;
    bool importClicked=false;
    const float treeWidth=std::min(180.0f,std::max(105.0f,ImGui::GetContentRegionAvail().x*.26f));
    ImGui::BeginChild("##folders",ImVec2(treeWidth,0),true);
    std::set<fs::path> dirs(contentFolders_.begin(),contentFolders_.end());
    dirs.insert(fs::path{});
    std::function<void(const fs::path&)> drawFolder=[&](const fs::path& dir) {
        bool hasChildren=false;
        for(const auto& child:dirs) if(!child.empty() && child.parent_path()==dir) { hasChildren=true; break; }
        const std::string id=dir.generic_u8string();
        ImGui::PushID(id.c_str());
        ImGuiTreeNodeFlags flags=ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
        if(folder==id) flags|=ImGuiTreeNodeFlags_Selected;
        if(!hasChildren) flags|=ImGuiTreeNodeFlags_Leaf|ImGuiTreeNodeFlags_NoTreePushOnOpen;
        const std::string label="        "+(dir.empty()?std::string("Content"):dir.filename().u8string())+"###folder";
        const bool open=ImGui::TreeNodeEx(label.c_str(),flags);
        const ImVec2 rowMin=ImGui::GetItemRectMin();
        ImGui::GetWindowDrawList()->AddText(ImVec2(rowMin.x+ImGui::GetTreeNodeToLabelSpacing(),rowMin.y+ImGui::GetStyle().FramePadding.y),IM_COL32(201,163,90,255),u8"\ue0d7");
        if(ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) folder=id;
        if(open && hasChildren) { for(const auto& child:dirs) if(!child.empty() && child.parent_path()==dir) drawFolder(child); ImGui::TreePop(); }
        ImGui::PopID();
    };
    drawFolder(fs::path{}); ImGui::EndChild(); ImGui::SameLine();
    ImGui::BeginChild("##assetBrowser",ImVec2(0,0),false);
    if (ImGui::Button(u8"\ue13d New")) ImGui::OpenPopup("NewContent");
    if (ImGui::BeginPopup("NewContent")) {
        if (ImGui::MenuItem("New World")) NewWorld();
        if (ImGui::MenuItem("New Material")) NewMaterial();
        ImGui::EndPopup();
    }
    ImGui::SameLine(); importClicked=ImGui::Button(u8"\ue0b2 Import");
    ImGui::SameLine(); if(ImGui::Button(u8"\ue145")) { content_.clear(); ScanContent(); }
    ImGui::SameLine(); ImGui::TextDisabled("Content/%s",folder.c_str());
    ImGui::Separator();
    for(int i=0;i<6;++i) {
        if(i) ImGui::SameLine();
        bool on=cbFilter_==i;
        if(EditorWidgets::FilterChip(tabs[i], i?AssetColor(tabs[i]):IM_COL32(61,139,255,255), &on)) cbFilter_=i;
    }
    ImGui::SetNextItemWidth(-1);
    if(ImGui::InputTextWithHint("##assetSearch",u8"\ue151 Search assets...",search.InputBuf,IM_ARRAYSIZE(search.InputBuf))) search.Build();
    ImGui::Separator();
    const float cell=104.0f;
    const int cols=std::max(1,(int)(ImGui::GetContentRegionAvail().x/cell));
    int shown=0;
    fs::path toDelete, renFrom, renTo;
    for(int i=0;i<(int)content_.size();++i) {
        const FEditorContentAsset& e=content_[i];
        const std::string cat=e.category;
        const std::string name=e.relativePath.generic_u8string();
        const std::string leaf=e.relativePath.filename().u8string();
        const fs::path selectedFolder=fs::u8path(folder);
        const fs::path parent=e.relativePath.parent_path();
        auto parentIt=parent.begin(); bool inSubtree=true;
        for(auto it=selectedFolder.begin();it!=selectedFolder.end();++it) {
            if(parentIt==parent.end() || *parentIt!=*it) { inSubtree=false; break; }
            ++parentIt;
        }
        if(!inSubtree) continue;
        if(cbFilter_!=0 && cat!=tabs[cbFilter_]) continue;
        if(!search.PassFilter(name.c_str())) continue;
        if(shown % cols) ImGui::SameLine(0,8);
        ImGui::PushID(i);
        ImGui::BeginGroup();
        if(EditorWidgets::AssetTile("asset",leaf.c_str(),cat.c_str(),AssetGlyph(cat),AssetColor(cat),selectedAsset==name) && e.codePageSupported) selectedAsset=name;
        if (!e.codePageSupported) ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), IM_COL32(0,0,0,145), 4.f);
        if (!e.codePageSupported && ImGui::IsItemHovered()) ImGui::SetTooltip("code page unsupported name");

        // Mesh / Material / Texture / HDRI assets are drag sources -> drop onto a
        // slot. HDRI (.hdr) and Texture both drag as ASSET_TEX so an .hdr can be
        // dropped onto an Environment Light's Sky Image slot.
        if (e.codePageSupported && (cat == "Mesh" || cat == "Material" || cat == "Texture" || cat == "HDRI" || cat == "Script") && ImGui::BeginDragDropSource(ImGuiDragDropFlags_None))
        {
            std::string full = ResolveEditorContentPath(contentDir_, e).generic_u8string();
            const char* pl = cat == "Mesh" ? "ASSET_MESH" : cat == "Material" ? "ASSET_MAT" :
                cat == "Script" ? "ASSET_LUA" : "ASSET_TEX";
            ImGui::SetDragDropPayload(pl, full.c_str(), full.size() + 1);
            ImGui::Text("%s %s", e.icon.c_str(), name.c_str());
            ImGui::EndDragDropSource();
        }

        if (e.codePageSupported && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            std::string full;
            if (EditorLegacyPathFromUtf8(ResolveEditorContentPath(contentDir_, e).generic_u8string(), full)) {
                if      (cat == "World")    LoadWorld(full);
                else if (cat == "Mesh")     ImportAsset(full);
                else if (cat == "Material") { matEditPath_ = full; showMatEditor_ = true; }
            }
            // HDRI: assign via an Environment Light's Sky Image slot (drag the .hdr there).
        }
        if (ImGui::BeginPopupContextItem("ctx"))
        {
            const std::string utf8 = ResolveEditorContentPath(contentDir_, e).generic_u8string();
            std::string full;
            if (cat == "World"    && ImGui::MenuItem("Open", nullptr, false, e.codePageSupported) && EditorLegacyPathFromUtf8(utf8, full)) LoadWorld(full);
            if (cat == "Mesh"     && ImGui::MenuItem("Add to Scene", nullptr, false, e.codePageSupported) && EditorLegacyPathFromUtf8(utf8, full)) ImportAsset(full);
            if (cat == "Material" && ImGui::MenuItem("Edit Material", nullptr, false, e.codePageSupported) && EditorLegacyPathFromUtf8(utf8, full)) { matEditPath_ = full; showMatEditor_ = true; }
            if (cat == "Material" && ImGui::MenuItem("Apply to Selected", nullptr, false, !playing_ && e.codePageSupported) && EditorLegacyPathFromUtf8(utf8, full)) ApplyMaterialToSelected(full);
            if (cat == "HDRI") ImGui::TextDisabled("Drag onto an Env Light's Sky Image");
            if (cat == "Script") ImGui::TextDisabled("Drag onto a Script Component");
            if (ImGui::MenuItem("Rename")) { cbRename_ = i; std::snprintf(cbBuf_, sizeof(cbBuf_), "%s", e.relativePath.filename().u8string().c_str()); }
            if (ImGui::MenuItem("Delete")) toDelete = e.relativePath;
            ImGui::EndPopup();
        }

        if (cbRename_ == i)
        {
            ImGui::SetNextItemWidth(80);
            if (ImGui::InputText("##ren", cbBuf_, sizeof(cbBuf_), ImGuiInputTextFlags_EnterReturnsTrue))
            {
                const fs::path leaf=fs::u8path(cbBuf_);
                if (!leaf.empty() && leaf == leaf.filename() && leaf != "." && leaf != "..")
                { renFrom = e.relativePath; renTo = e.relativePath.parent_path() / leaf; }
                cbRename_ = -1;
            }
            if (ImGui::IsItemDeactivated()) cbRename_ = -1;
        }
        ImGui::EndGroup();
        ImGui::PopID();
        ++shown;
    }
    if (shown == 0) ImGui::TextDisabled("(no assets in this filter)");

    if (ImGui::BeginPopupContextWindow("cbWin",
            ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
    {
        if (ImGui::MenuItem("New World"))         NewWorld();
        if (ImGui::MenuItem("New Material"))      NewMaterial();
        if (ImGui::MenuItem("Import OBJ/FBX...")) importClicked = true;
        if (ImGui::MenuItem("Refresh"))           { content_.clear(); ScanContent(); }
        ImGui::EndPopup();
    }

    ImGui::EndChild();

    // Native OS file picker (blocks until the user picks/cancels). Deferred to
    // here so it is never invoked while an ImGui popup is mid-frame.
    if (importClicked)
    {
        std::string p = FFileDialog::OpenAsset();
        if (!p.empty()) ImportAsset(p);
    }

    if (!toDelete.empty())
    {
        std::string error;
        DeleteEditorContentAsset(contentDir_, FEditorContentAsset{ toDelete, {}, {} }, error);
        content_.clear(); ScanContent();
    }
    if (!renFrom.empty() && !renTo.empty() && renFrom != renTo)
    {
        std::string error;
        RenameEditorContentAsset(contentDir_, FEditorContentAsset{ renFrom, {}, {} }, renTo.filename(), error);
        content_.clear(); ScanContent();
    }
}

void EditorEngine::DrawBuildLog()
{
    ImGui::SetNextWindowSize(ImVec2(620, 360), ImGuiCond_FirstUseEver);
    ImGuiWindowClass panelClass; panelClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoWindowMenuButton | ImGuiDockNodeFlags_NoCloseButton;
    ImGui::SetNextWindowClass(&panelClass);
    const char* title = buildMgr_.IsRunning() ? u8"\ue20a Build Log [Running]###BuildLog" :
        buildMgr_.Done() ? (buildMgr_.Succeeded() ? u8"\ue20a Build Log [OK]###BuildLog" : u8"\ue20a Build Log [FAIL]###BuildLog") : u8"\ue20a Build Log###BuildLog";
    if (ImGui::Begin(title, &showBuildLog_, ImGuiWindowFlags_NoFocusOnAppearing))
    {
        const char* status = buildMgr_.IsRunning() ? "Building..."
                           : buildMgr_.Done() ? (buildMgr_.Succeeded() ? "Succeeded" : "Failed")
                           : "Idle";
        const ImVec4 col = buildMgr_.IsRunning() ? ImVec4(0.88f, 0.78f, 0.25f, 1)
                         : (buildMgr_.Done() && buildMgr_.Succeeded()) ? ImVec4(0.30f, 0.78f, 0.42f, 1)
                         : (buildMgr_.Done()) ? ImVec4(0.90f, 0.35f, 0.30f, 1)
                                              : ImVec4(0.6f, 0.6f, 0.6f, 1);
        ImGui::TextColored(col, "Status: %s", status);
        ImGui::SameLine();
        ImGui::BeginDisabled(buildMgr_.IsRunning());
        if (ImGui::SmallButton("Rebuild Engine")) buildMgr_.Start("Engine.sln", "Debug", "Engine");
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
        ImGui::SameLine(ImGui::GetWindowWidth() - 100);
        ImGui::TextDisabled("%.0f FPS", ImGui::GetIO().Framerate);
    }
}
void FEditorToolbar::Draw() { editor_.DrawToolbar(); }
void FEditorMenuBar::Draw() { editor_.DrawMenuBar(); }
void FEditorBottomTabs::Draw() { editor_.DrawBuildLog(); }
void FEditorStatusBar::Draw() { editor_.DrawStatusBar(0,0,0,0); }
void FEditorOutliner::Draw() { editor_.DrawOutliner(); }
void FEditorContentBrowser::Draw() { editor_.DrawContentBrowser(); }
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
namespace { bool vec3Activated = false; }
bool Vec3Activated() { return vec3Activated; }
bool Vec3Row(const char* label, float* xyz, float speed, float min, float max)
{
    vec3Activated=false; bool changed=false; ImGui::PushID(label);
    ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(label); ImGui::SameLine(78.0f);
    const float width=std::max(18.0f,(ImGui::GetContentRegionAvail().x-8.0f)/3.0f);
    const ImU32 colors[]={IM_COL32(217,73,61,255),IM_COL32(91,180,80,255),IM_COL32(61,123,224,255)};
    for(int axis=0;axis<3;++axis) {
        if(axis) ImGui::SameLine(0,4); ImGui::PushID(axis); ImGui::SetNextItemWidth(width);
        changed |= ImGui::DragFloat("##value", &xyz[axis], speed, min, max, "%.2f");
        vec3Activated |= ImGui::IsItemActivated();
        const ImVec2 a=ImGui::GetItemRectMin(), b=ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddRectFilled(a,ImVec2(a.x+3,b.y),colors[axis],3.0f);
        ImGui::PopID();
    }
    ImGui::PopID(); return changed;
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
