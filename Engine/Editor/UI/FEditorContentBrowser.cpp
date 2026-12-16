#ifndef GAME_BUILD
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../EditorEngine.h"
#include "FEditorPanels.h"
#include "FEditorWidgets.h"
#include "FEditorAssetWorkflow.h"
#include "FFileDialog.h"
#include "../../Script/FScriptPath.h"
#include "imgui.h"
#include <algorithm>
#include <cstdio>
#include <cctype>
#include <filesystem>
#include <functional>
#include <set>
#include <stdexcept>
#include <windows.h>
#include <shellapi.h>
#pragma comment(lib, "Shell32.lib")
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
void EditorEngine::NavigateContentFolder(const std::string& folder)
{
    if (folder == cbFolder_) return;
    cbBack_.push_back(cbFolder_); cbForward_.clear(); cbFolder_ = folder; cbRenamePath_.clear();
    if (!cbSelected_.empty() && std::filesystem::u8path(cbSelected_).parent_path()!=std::filesystem::u8path(folder)) cbSelected_.clear();
}

void EditorEngine::DuplicateContentAsset(const std::string& relative)
{
    namespace fs = std::filesystem;
    try {
        const fs::path source=fs::u8path(relative);
        std::string ext=source.extension().u8string();
        std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        if (ext!=".world" && ext!=".material" && ext!=".lua") { cbStatus_="Duplicate supports world, material and Lua files."; return; }
        fs::path result;
        if (CopyEditorContentEntry(contentDir_,source,source.parent_path(),result,cbStatus_)) {
            NavigateContentFolder(result.parent_path().generic_u8string());
            cbSelected_=cbRenamePath_=result.generic_u8string(); cbRenameFocus_=true; cbFilter_=0; cbSearch_[0]='\0';
            std::snprintf(cbBuf_,sizeof(cbBuf_),"%s",result.filename().u8string().c_str()); cbRescan_=true;
        }
    } catch (const std::exception& e) { cbStatus_=e.what(); }
}

void EditorEngine::DrawContentBrowser()
{
    // Route Delete while the browser window is current. Its asset tiles live in
    // a child window, so a global NavWindow check can miss keyboard focus.
    ImGuiIO& io = ImGui::GetIO();
    if (!playing_ && !reloadDeferred_ && !pendingPlayBuild_ && !pendingPlayLaunch_ &&
        !landscapeDrag_ && !gizmoWasUsing_ && !flying_ && !io.MouseDown[ImGuiMouseButton_Right] &&
        !io.WantTextInput && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
        ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !cbSelected_.empty())
        cbPendingDelete_ = cbSelected_;
    namespace fs = std::filesystem;
    bool newScriptClicked = false;
    const char* tabs[] = { "All", "World", "Mesh", "Material", "Texture", "Script" };
    if (cbWatchDir_ != contentDir_ || !cbWatch_) {
        if (cbWatch_) FindCloseChangeNotification(static_cast<HANDLE>(cbWatch_));
        const auto root = fs::absolute(fs::u8path(contentDir_));
        HANDLE h = FindFirstChangeNotificationW(root.c_str(), TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE);
        cbWatch_ = h == INVALID_HANDLE_VALUE ? nullptr : h; cbWatchDir_ = contentDir_;
    }
    if (cbWatch_) {
        const DWORD state = WaitForSingleObject(static_cast<HANDLE>(cbWatch_), 0);
        if (state == WAIT_OBJECT_0) cbDirtyAt_ = ImGui::GetTime();
        if (state == WAIT_FAILED || (state == WAIT_OBJECT_0 && !FindNextChangeNotification(static_cast<HANDLE>(cbWatch_)))) {
            FindCloseChangeNotification(static_cast<HANDLE>(cbWatch_)); cbWatch_ = nullptr;
        }
    }
    if (!cbRenamePath_.empty() && ResolveEditorContentEntryForShell(contentDir_, fs::u8path(cbRenamePath_)).empty()) {
        cbRenamePath_.clear(); cbRenameFocus_ = false;
    }
    const bool rescan = cbRescan_ || (cbRenamePath_.empty() && cbDirtyAt_ >= 0 && ImGui::GetTime() - cbDirtyAt_ > .3);
    if (rescan) { ScanContent(); cbRescan_ = false; cbDirtyAt_ = -1; }
    const std::string previousFolder = cbFolder_;
    while (!cbFolder_.empty() && ResolveEditorContentFolder(contentDir_, fs::u8path(cbFolder_)).empty())
        cbFolder_ = fs::u8path(cbFolder_).parent_path().generic_u8string();
    if (cbFolder_ != previousFolder) { cbRenamePath_.clear(); cbRenameFocus_ = false; }
    if (!cbFolder_.empty()) {
        const std::wstring requested = fs::u8path(cbFolder_).generic_wstring();
        for (const auto& folder : contentFolders_) {
            const std::wstring scanned = folder.generic_wstring();
            if (CompareStringOrdinal(scanned.c_str(), -1, requested.c_str(), -1, TRUE) == CSTR_EQUAL) {
                cbFolder_ = folder.generic_u8string(); break;
            }
        }
    }
    if (rescan && !cbRenamePath_.empty()) {
        const fs::path target = fs::u8path(cbRenamePath_);
        const bool foundFolder = std::find(contentFolders_.begin(), contentFolders_.end(), target) != contentFolders_.end();
        const bool foundFile = std::any_of(content_.begin(), content_.end(), [&](const FEditorContentAsset& entry) { return entry.relativePath == target; });
        if (!foundFolder && !foundFile) { cbRenamePath_.clear(); cbRenameFocus_ = false; }
    }
    ImGuiTextFilter search(cbSearch_);
    if (!cbSelected_.empty() && !cbRescan_) {
        const fs::path selected=fs::u8path(cbSelected_), folder=fs::u8path(cbFolder_);
        bool visible=false;
        for (const auto& dir:contentFolders_) if (dir==selected && dir.parent_path()==folder && !search.IsActive() && cbFilter_==0) visible=true;
        for (const auto& entry:content_) if (entry.relativePath==selected) {
            const fs::path relative=entry.relativePath.parent_path().lexically_relative(folder);
            const bool within=folder.empty() || entry.relativePath.parent_path()==folder || (!relative.empty() && *relative.begin()!="..");
            visible=within && (search.IsActive() || entry.relativePath.parent_path()==folder) &&
                (cbFilter_==0 || entry.category==tabs[cbFilter_]) && search.PassFilter(cbSelected_.c_str());
        }
        if (!visible) cbSelected_.clear();
    }
    auto rename = [&](const std::string& path) {
        NavigateContentFolder(fs::u8path(path).parent_path().generic_u8string());
        cbFilter_ = 0; search.Clear(); cbSearch_[0]='\0'; cbSelected_=path;
        cbRenamePath_ = path; cbRenameFocus_ = true; std::snprintf(cbBuf_, sizeof(cbBuf_), "%s", fs::u8path(path).filename().u8string().c_str());
    };
    auto createFolder = [&]() {
        fs::path out; if (CreateEditorContentFolder(contentDir_, fs::u8path(cbFolder_), {}, out, cbStatus_)) {
            cbRescan_ = true; rename(out.generic_u8string());
            // Show the new item before entering rename mode on the next frame.
            cbDirtyAt_ = -1;
        }
    };
    auto showExplorer = [&](const std::string& path) {
        const fs::path full = ResolveEditorContentEntryForShell(contentDir_, fs::u8path(path));
        if (full.empty()) { cbStatus_ = "Cannot open this Content entry."; return; }
        const std::wstring args = fs::is_directory(full) ? L"\"" + full.wstring() + L"\"" : L"/select,\"" + full.wstring() + L"\"";
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL)) <= 32)
            cbStatus_ = "Could not open Explorer.";
    };
    auto dropTarget = [&](const std::string& destination) {
        if (!ImGui::BeginDragDropTarget()) return;
        const char* types[] = {"ASSET_MESH", "ASSET_MAT", "ASSET_TEX", "ASSET_LUA", "CONTENT_FILE", "CONTENT_FOLDER"};
        for (const char* type : types) if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(type)) {
            const fs::path root = fs::absolute(fs::u8path(contentDir_)).lexically_normal();
            const fs::path source = fs::u8path(static_cast<const char*>(payload->Data)).lexically_normal().lexically_relative(root);
            QueueContentMove(source, fs::u8path(destination) / source.filename());
        }
        ImGui::EndDragDropTarget();
    };
    auto context = [&](const std::string& path) {
        if (path.empty()) return;
        if (ImGui::BeginPopupContextItem("folderCtx")) {
            if (ImGui::MenuItem("Cut", "Ctrl+X")) { cbSelected_=path; cbClipboard_=path; cbClipboardCut_=true; }
            if (ImGui::MenuItem("Rename", "F2")) rename(path);
            if (ImGui::MenuItem("Delete", "Del")) { cbPendingDelete_ = path; }
            if (ImGui::MenuItem("Show in Explorer")) showExplorer(path);
            ImGui::EndPopup();
        }
    };
    bool importClicked=false, newWorldClicked=false, newMaterialClicked=false;
    fs::path deferredWorld; std::string deferredImport;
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
        if(cbFolder_==id) flags|=ImGuiTreeNodeFlags_Selected;
        if(!hasChildren) flags|=ImGuiTreeNodeFlags_Leaf|ImGuiTreeNodeFlags_NoTreePushOnOpen;
        const std::string label="        "+(dir.empty()?std::string("Content"):dir.filename().u8string())+"###folder";
        const bool open=ImGui::TreeNodeEx(label.c_str(),flags);
        const ImVec2 rowMin=ImGui::GetItemRectMin();
        ImGui::GetWindowDrawList()->AddText(ImVec2(rowMin.x+ImGui::GetTreeNodeToLabelSpacing(),rowMin.y+ImGui::GetStyle().FramePadding.y),IM_COL32(201,163,90,255),u8"\ue0d7");
        if(ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) NavigateContentFolder(id);
        dropTarget(id); context(id);
        if(open && hasChildren) { for(const auto& child:dirs) if(!child.empty() && child.parent_path()==dir) drawFolder(child); ImGui::TreePop(); }
        ImGui::PopID();
    };
    drawFolder(fs::path{}); ImGui::EndChild(); ImGui::SameLine();
    ImGui::BeginChild("##assetBrowser",ImVec2(0,0),false);
    if (ImGui::Button(u8"\ue13d New")) ImGui::OpenPopup("NewContent");
    if (ImGui::BeginPopup("NewContent")) {
        if (ImGui::MenuItem("New Folder")) createFolder();
        if (ImGui::MenuItem("New World")) newWorldClicked = true;
        if (ImGui::MenuItem("New Material")) newMaterialClicked = true;
        if (ImGui::MenuItem("Lua Script")) newScriptClicked = true;
        ImGui::EndPopup();
    }
    ImGui::SameLine(); importClicked=ImGui::Button(u8"\ue0b2 Import");
    ImGui::SameLine(); if(ImGui::Button(u8"\ue145")) cbRescan_ = true;
    ImGui::SameLine(); ImGui::BeginDisabled(cbBack_.empty());
    if (ImGui::Button("<")) { cbForward_.push_back(cbFolder_); cbFolder_ = cbBack_.back(); cbBack_.pop_back(); cbRenamePath_.clear(); cbSelected_.clear(); } ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::BeginDisabled(cbForward_.empty());
    if (ImGui::Button(">")) { cbBack_.push_back(cbFolder_); cbFolder_ = cbForward_.back(); cbForward_.pop_back(); cbRenamePath_.clear(); cbSelected_.clear(); } ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::BeginDisabled(cbFolder_.empty());
    if (ImGui::Button("Up")) NavigateContentFolder(fs::u8path(cbFolder_).parent_path().generic_u8string()); ImGui::EndDisabled();
    ImGui::SameLine(); if (ImGui::Button("Content")) NavigateContentFolder(""); dropTarget("");
    fs::path crumb; const fs::path currentCrumb = fs::u8path(cbFolder_);
    for (const auto& part : currentCrumb) { crumb /= part; ImGui::SameLine(); ImGui::TextUnformatted(">"); ImGui::SameLine();
        ImGui::PushID(crumb.generic_u8string().c_str()); if (ImGui::Button(part.u8string().c_str())) NavigateContentFolder(crumb.generic_u8string());
        dropTarget(crumb.generic_u8string()); ImGui::PopID(); }

    ImGui::Separator();
    for(int i=0;i<6;++i) {
        if(i) ImGui::SameLine();
        bool on=cbFilter_==i;
        if(EditorWidgets::FilterChip(tabs[i], i?AssetColor(tabs[i]):IM_COL32(61,139,255,255), &on)) { cbFilter_=i; cbRenamePath_.clear(); cbSelected_.clear(); }
    }
    ImGui::SetNextItemWidth(-1);
    if(ImGui::InputTextWithHint("##assetSearch",u8"\ue151 Search assets...",search.InputBuf,IM_ARRAYSIZE(search.InputBuf))) { search.Build(); std::snprintf(cbSearch_,sizeof(cbSearch_),"%s",search.InputBuf); cbRenamePath_.clear(); cbSelected_.clear(); }
    ImGui::Separator();
    const float cell=104.0f;
    const int cols=std::max(1,(int)(ImGui::GetContentRegionAvail().x/cell));
    int shown=0;
    fs::path renFrom, renTo;
    if (!search.IsActive() && cbFilter_ == 0) for (const auto& dir : contentFolders_) {
        if (dir.empty() || dir.parent_path() != fs::u8path(cbFolder_)) continue;
        const std::string name = dir.generic_u8string();
        if (shown % cols) ImGui::SameLine(0,8); ImGui::PushID(name.c_str()); ImGui::BeginGroup();
        if (EditorWidgets::AssetTile("folder", dir.filename().u8string().c_str(), "Folder", u8"\ue0d7", IM_COL32(201,163,90,255), cbSelected_ == name)) cbSelected_ = name;
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) NavigateContentFolder(name);
        if (ImGui::BeginDragDropSource()) { const std::string full = ResolveEditorContentFolder(contentDir_, dir).generic_u8string();
            ImGui::SetDragDropPayload("CONTENT_FOLDER", full.c_str(), full.size()+1); ImGui::TextUnformatted(name.c_str()); ImGui::EndDragDropSource(); }
        dropTarget(name); context(name);
        if (cbRenamePath_ == name) { ImGui::SetNextItemWidth(80); if (cbRenameFocus_) { ImGui::SetKeyboardFocusHere(); cbRenameFocus_ = false; }
            if (ImGui::InputText("##ren", cbBuf_, sizeof(cbBuf_), ImGuiInputTextFlags_EnterReturnsTrue)) {
                try { renTo=fs::u8path(cbBuf_); renFrom=dir; } catch (const std::exception&) { cbStatus_ = "Invalid name."; }
                cbRenamePath_.clear(); cbRenameFocus_ = false;
            }
            else if (ImGui::IsItemDeactivated()) cbRenamePath_.clear(); }
        ImGui::EndGroup(); ImGui::PopID(); ++shown;
    }

    for(int i=0;i<(int)content_.size();++i) {
        const FEditorContentAsset& e=content_[i];
        const std::string cat=e.category;
        const std::string name=e.relativePath.generic_u8string();
        const std::string leaf=e.relativePath.filename().u8string();
        const fs::path selectedFolder=fs::u8path(cbFolder_);
        const fs::path parent=e.relativePath.parent_path();
        auto parentIt=parent.begin(); bool inSubtree=true;
        for(auto it=selectedFolder.begin();it!=selectedFolder.end();++it) {
            if(parentIt==parent.end() || *parentIt!=*it) { inSubtree=false; break; }
            ++parentIt;
        }
        if(!inSubtree || (!search.IsActive() && parent != selectedFolder)) continue;
        if(cbFilter_!=0 && cat!=tabs[cbFilter_]) continue;
        if(!search.PassFilter(name.c_str())) continue;
        if(shown % cols) ImGui::SameLine(0,8);
        ImGui::PushID(name.c_str());
        ImGui::BeginGroup();
        if(EditorWidgets::AssetTile("asset",leaf.c_str(),cat.c_str(),AssetGlyph(cat),AssetColor(cat),cbSelected_==name) && (e.codePageSupported || cat=="World")) cbSelected_=name;
        if (!e.codePageSupported && cat!="World") ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), IM_COL32(0,0,0,145), 4.f);
        if (!e.codePageSupported && cat!="World" && ImGui::IsItemHovered()) ImGui::SetTooltip("code page unsupported name");

        // Mesh / Material / Texture / HDRI assets are drag sources -> drop onto a
        // slot. HDRI (.hdr) and Texture both drag as ASSET_TEX so an .hdr can be
        // dropped onto an Environment Light's Sky Image slot.
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_None))
        {
            std::string full = ResolveEditorContentPath(contentDir_, e).generic_u8string();
            const bool eligibleScript = cat == "Script" && !SelectEditorScriptAsset(contentDir_, content_, static_cast<size_t>(i)).empty();
            const char* pl = !e.codePageSupported ? "CONTENT_FILE" : cat == "Mesh" ? "ASSET_MESH" : cat == "Material" ? "ASSET_MAT" :
                eligibleScript ? "ASSET_LUA" : (cat == "Texture" || cat == "HDRI") ? "ASSET_TEX" : "CONTENT_FILE";
            ImGui::SetDragDropPayload(pl, full.c_str(), full.size() + 1);
            ImGui::Text("%s %s", e.icon.c_str(), name.c_str());
            ImGui::EndDragDropSource();
        }

        if ((e.codePageSupported || cat == "Script" || cat == "World") && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            std::string full;
            if (cat == "World") deferredWorld=ResolveEditorContentPath(contentDir_,e);
            else if (cat == "Script") { try { EditScriptWithShell(ResolveEditorContentPath(contentDir_, e), cbStatus_); } catch (...) { cbStatus_ = "Could not open a script editor."; } }
            else if (EditorLegacyPathFromUtf8(ResolveEditorContentPath(contentDir_, e).generic_u8string(), full)) {
                if      (cat == "Mesh")     deferredImport = full;
                else if (cat == "Material") { matEditPath_ = full; showMatEditor_ = true; }
            }
            // HDRI: assign via an Environment Light's Sky Image slot (drag the .hdr there).
        }
        if (ImGui::BeginPopupContextItem("ctx"))
        {
            const std::string utf8 = ResolveEditorContentPath(contentDir_, e).generic_u8string();
            std::string full;
            if (cat == "World"    && ImGui::MenuItem("Open")) deferredWorld = ResolveEditorContentPath(contentDir_, e);
            if (cat == "Mesh"     && ImGui::MenuItem("Add to Scene", nullptr, false, e.codePageSupported) && EditorLegacyPathFromUtf8(utf8, full)) deferredImport = full;
            if (cat == "Material" && ImGui::MenuItem("Edit Material", nullptr, false, e.codePageSupported) && EditorLegacyPathFromUtf8(utf8, full)) { matEditPath_ = full; showMatEditor_ = true; }
            if (cat == "Material" && ImGui::MenuItem("Apply to Selected", nullptr, false, !playing_ && e.codePageSupported) && EditorLegacyPathFromUtf8(utf8, full)) ApplyMaterialToSelected(full);
            if (cat == "Script" && ImGui::MenuItem("Open")) { try { EditScriptWithShell(ResolveEditorContentPath(contentDir_, e), cbStatus_); } catch (...) { cbStatus_ = "Could not open a script editor."; } }
            if (cat == "Script" && SelectEditorScriptAsset(contentDir_, content_, static_cast<size_t>(i)).empty() && ImGui::MenuItem("Import into Scripts")) {
                const auto result = ImportEditorLuaScript(ResolveEditorContentPath(contentDir_, e), contentDir_);
                cbStatus_ = result.validationMessage;
                if (result.succeeded) { cbSelected_ = result.projectRelativePath.lexically_relative("Content").generic_u8string(); cbRescan_ = true; }
            }
            if (cat == "HDRI") ImGui::TextDisabled("Drag onto an Env Light's Sky Image");
            if (cat == "Script") ImGui::TextDisabled("Drag onto a Script Component");
            if (ImGui::MenuItem("Cut", "Ctrl+X")) { cbSelected_ = name; cbClipboard_ = name; cbClipboardCut_ = true; }
            if (ImGui::MenuItem("Copy", "Ctrl+C")) { cbSelected_ = name; cbClipboard_ = name; cbClipboardCut_ = false; }
            if ((cat == "World" || cat == "Material" || cat == "Script") && ImGui::MenuItem("Duplicate", "Ctrl+D")) DuplicateContentAsset(name);
            if (ImGui::MenuItem("Rename", "F2")) rename(name);
            if (ImGui::MenuItem("Delete", "Del")) { cbPendingDelete_ = name; }
            if (ImGui::MenuItem("Show in Explorer")) showExplorer(name);
            ImGui::EndPopup();
        }

        if (cbRenamePath_ == name)
        {
            ImGui::SetNextItemWidth(80); if (cbRenameFocus_) { ImGui::SetKeyboardFocusHere(); cbRenameFocus_ = false; }
            if (ImGui::InputText("##ren", cbBuf_, sizeof(cbBuf_), ImGuiInputTextFlags_EnterReturnsTrue))
            {
                try { renTo = fs::u8path(cbBuf_); renFrom = e.relativePath; }
                catch (const std::exception&) { cbStatus_ = "Invalid name."; }
                cbRenamePath_.clear(); cbRenameFocus_ = false;
            }
            if (ImGui::IsItemDeactivated()) cbRenamePath_.clear();
        }
        ImGui::EndGroup();
        ImGui::PopID();
        ++shown;
    }
    if (shown == 0) ImGui::TextDisabled("(no assets in this filter)");

    if (ImGui::BeginPopupContextWindow("cbWin",
            ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
    {
        if (ImGui::MenuItem("New Folder"))        createFolder();
        if (ImGui::MenuItem("New World"))         newWorldClicked = true;
        if (ImGui::MenuItem("New Material"))      newMaterialClicked = true;
        if (ImGui::MenuItem("Lua Script")) newScriptClicked = true;
        if (ImGui::MenuItem("Import Asset...")) importClicked = true;
        if (ImGui::MenuItem("Refresh"))           { cbRescan_ = true; }
        ImGui::EndPopup();
    }

    fs::path createdScript;
    if (newScriptClicked) { cbStatus_.clear(); ImGui::OpenPopup("CreateLuaScript"); }
    if (DrawEditorLuaScriptDialog("CreateLuaScript", contentDir_, fs::u8path(cbFolder_), false, createdScript, cbStatus_)) {
        cbRescan_ = true; cbSelected_ = createdScript.lexically_relative(fs::absolute(fs::u8path(contentDir_))).generic_u8string();
        NavigateContentFolder(fs::u8path(cbSelected_).parent_path().generic_u8string());
    }
    if (!cbStatus_.empty()) { ImGui::TextColored(ImVec4(.75f,.35f,.35f,1), "%s", cbStatus_.c_str()); ImGui::SameLine(); if (ImGui::SmallButton("x")) cbStatus_.clear(); }
    ImGui::EndChild();

    if (newWorldClicked) RequestWorldAction(EWorldRequest::New);
    if (newMaterialClicked) NewMaterial();
    if (!deferredWorld.empty()) RequestWorldAction(EWorldRequest::Open, deferredWorld);
    if (!deferredImport.empty()) ImportAsset(deferredImport);

    constexpr std::uint32_t browserImportDialog=1;
    if (importClicked) fileDialogs_.Request(browserImportDialog,this,false);
    {
        try {
            const fs::path source = fileDialogs_.Consume(browserImportDialog,this);
            if (!source.empty()) {
                std::string ext = source.extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                const std::set<std::string> supported = {".obj", ".fbx", ".mesh", ".world", ".material", ".lua", ".hdr", ".png", ".jpg", ".jpeg"};
                if (!supported.count(ext)) cbStatus_ = "Unsupported asset type.";
                else {
                    fs::path destination = fs::u8path(cbFolder_);
                    if (ext == ".lua" && (destination.empty() || CompareStringOrdinal(destination.begin()->c_str(), -1, L"Scripts", -1, TRUE) != CSTR_EQUAL)) {
                        destination = "Scripts";
                        if (ResolveEditorContentFolder(contentDir_, destination).empty()) { fs::path made; if (!CreateEditorContentFolder(contentDir_, {}, destination, made, cbStatus_)) throw std::runtime_error(cbStatus_); }
                    }
                    if (ext == ".lua") NormalizeScriptProjectPath(fs::path("Content") / destination / source.filename());
                    fs::path out;
                    if (ImportEditorContentFile(contentDir_, source, destination, out, cbStatus_)) {
                        cbSelected_ = out.generic_u8string(); cbRescan_ = true; NavigateContentFolder(destination.generic_u8string());
                    }
                }
            }
        } catch (const std::exception& e) { cbStatus_ = e.what(); }
    }

    if (!renFrom.empty()) {
        if (renTo.empty() || renTo != renTo.filename() || renTo == "." || renTo == "..") cbStatus_ = "Enter a single valid name.";
        else QueueContentMove(renFrom, renFrom.parent_path() / renTo);
    }
    if (!pendingContentFrom_.empty()) ImGui::OpenPopup("Move Content?");
    if (ImGui::BeginPopupModal("Move Content?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("Move %s to %s?", pendingContentFrom_.generic_u8string().c_str(), pendingContentTo_.generic_u8string().c_str());
        if (!pendingContentReferences_.empty()) {
            ImGui::TextUnformatted("References found:");
            for (const auto& reference : pendingContentReferences_) ImGui::BulletText("%s", reference.c_str());
            ImGui::TextWrapped("Script, mesh/material asset paths and project settings are updated. Texture/HDRI references and other files require manual review. Undo history is cleared.");
        }
        if (ImGui::Button("Move")) {
            if (ApplyContentMove(pendingContentFrom_, pendingContentTo_)) {
                if (cbClipboardCut_ && fs::u8path(cbClipboard_) == pendingContentFrom_) cbClipboard_.clear();
                pendingContentFrom_.clear(); pendingContentTo_.clear(); pendingContentReferences_.clear(); ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine(); if (ImGui::Button("Cancel")) { pendingContentFrom_.clear(); pendingContentTo_.clear(); pendingContentReferences_.clear(); ImGui::CloseCurrentPopup(); }
        if (!cbStatus_.empty()) ImGui::TextWrapped("%s", cbStatus_.c_str());
        ImGui::EndPopup();
    }
    if (!cbPendingDelete_.empty()) ImGui::OpenPopup("Delete?");
    if (ImGui::BeginPopupModal("Delete?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const fs::path full = ResolveEditorContentEntryForShell(contentDir_, fs::u8path(cbPendingDelete_));
        ImGui::Text("Delete Content/%s?", cbPendingDelete_.c_str());
        if (referenceDeletePath_ != fs::u8path(cbPendingDelete_)) { referenceDeletePath_ = fs::u8path(cbPendingDelete_); deleteContentReferences_ = FindContentReferences(referenceDeletePath_); }
        if (!deleteContentReferences_.empty()) { ImGui::TextUnformatted("References found:"); for (const auto& reference : deleteContentReferences_) ImGui::BulletText("%s", reference.c_str()); }
        if (!full.empty() && fs::is_directory(full)) {
            size_t count=0; std::error_code ec; fs::recursive_directory_iterator it(full, fs::directory_options::skip_permission_denied, ec), end;
            for (; !ec && it != end; it.increment(ec)) ++count; ImGui::Text("Contains %zu entries", count);
        }
        if (ImGui::Button("Delete")) {
            if (full.empty()) cbStatus_ = "Invalid Content entry.";
            else { std::wstring from = full.wstring(); from.push_back(L'\0'); from.push_back(L'\0'); SHFILEOPSTRUCTW op{};
                op.wFunc = FO_DELETE; op.pFrom = from.c_str(); op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_WANTNUKEWARNING;
                if (SHFileOperationW(&op) != 0 || op.fAnyOperationsAborted) cbStatus_ = "Could not move entry to the Recycle Bin.";
                else { UpdateMaterialPathsAfterContentChange(fs::u8path(cbPendingDelete_), {}); cbRescan_ = true; } }
            cbPendingDelete_.clear(); referenceDeletePath_.clear(); deleteContentReferences_.clear(); ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(); if (ImGui::Button("Cancel")) { cbPendingDelete_.clear(); referenceDeletePath_.clear(); deleteContentReferences_.clear(); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }

}

void FEditorContentBrowser::Draw() { editor_.DrawContentBrowser(); }
#endif
