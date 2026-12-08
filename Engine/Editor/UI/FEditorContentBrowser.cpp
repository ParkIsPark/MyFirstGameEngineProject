#ifndef GAME_BUILD
#include "../EditorEngine.h"
#include "FEditorPanels.h"
#include "FEditorWidgets.h"
#include "FEditorAssetWorkflow.h"
#include "FFileDialog.h"
#include "imgui.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <set>
namespace {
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

void FEditorContentBrowser::Draw() { editor_.DrawContentBrowser(); }
#endif
