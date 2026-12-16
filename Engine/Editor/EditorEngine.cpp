#include "../UI/FDemoHUD.h"
#include "../UI/UCanvasPanel.h"
#include "../Framework/UAudioSubsystem.h"

#ifndef GAME_BUILD
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include "EditorEngine.h"
#include "../Serialization/FArchive.h"
#include "UI/FEditorPanels.h"
#include "DeveloperSettingsPanel.h"
#include "TickableEditorObject.h"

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
#include "../Mesh/ULandscapeComponent.h"
#include "AActor.h"
#include "../World/APostProcessVolume.h"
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
#include "FSceneView.h"
#include "FProcess.h"
#include "FIniFile.h"
#include "FRenderQualitySettings.h"
#include "../Render/RenderingThread.h"
#include "FRenderQualityCVars.h"
#include "FConsoleManager.h"
#include "../RHI/FRHIDevice.h"
#include "../RHI/Vulkan/FVulkanDevice.h"
#include "../Script/UScriptComponent.h"
#include "../Script/UScriptSubsystem.h"
#include "../UI/UButton.h"
#include "../Script/UScriptWorldSubsystem.h"
#include "../Script/FScriptPath.h"
#include "UI/FReflectedDetails.h"
#include "../Framework/FWorldSubsystemCollection.h"

#include <cstdio>
#include <cstring>
#include <cfloat>
#include <cctype>
#include <cmath>
#include <sstream>
#include <fstream>
#include <iostream>
#include <filesystem>
#include <algorithm>
#include <functional>
#include <limits>
#include "../Core/Reflection/FClassInfo.h"
#include "stb_image.h"          // declaration only; impl lives in USkyHDRI.cpp

namespace {
struct FEditorSnapshotFailure : std::runtime_error { using std::runtime_error::runtime_error; };
uint64_t ModuleContentHash(const std::filesystem::path& path, uint64_t stamp, uintmax_t size) {
    static std::filesystem::path cachedPath;
    static uint64_t cachedStamp = 0, cachedHash = 0;
    static uintmax_t cachedSize = 0;
    if (path == cachedPath && stamp == cachedStamp && size == cachedSize) return cachedHash;
    cachedPath = path; cachedStamp = stamp; cachedSize = size; cachedHash = 0;
    std::ifstream input(path, std::ios::binary);
    if (!input) return 0;
    uint64_t hash = 14695981039346656037ull;
    char data[65536];
    while (input.read(data, sizeof(data)) || input.gcount())
        for (std::streamsize i=0; i<input.gcount(); ++i) { hash ^= static_cast<unsigned char>(data[i]); hash *= 1099511628211ull; }
    return cachedHash = input.bad() ? 0 : (hash ? hash : 1);
}
void RemoveReloadCopy(const std::filesystem::path& path) {
    if (path.empty()) return;
    std::error_code ec;
    const bool removed = std::filesystem::remove(path, ec);
    if (ec) { std::fprintf(stderr, "[GameModule] Could not remove reload copy: %s\n", ec.message().c_str()); return; }
    if (!removed && std::filesystem::exists(path, ec)) return;
    auto pdb = path; pdb.replace_extension(L".pdb");
    std::filesystem::remove(pdb, ec); ec.clear();
    std::filesystem::remove(path.parent_path(), ec);
}
}

void EditorEngine::ReportModuleFailure(const std::string& message) {
    moduleStatus_ = message;
    buildMgr_.Append("[GameModule] " + message);
    showBuildLog_ = true;
    std::fprintf(stderr, "[GameModule] %s\n", message.c_str());
}

void EditorEngine::ConfigureGameModule(FGameModuleHost& host) {
    gameModule_ = &host;
    observedDllStamp_ = host.LoadedStamp();
    observedDllSize_ = host.loadedSize_;
    HMODULE module = nullptr;
    wchar_t modulePath[32768] = {};
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&FDllWatcher::Stamp), &module)) {
        const DWORD length = GetModuleFileNameW(module, modulePath, 32768);
        if (length && length < 32768) runningEngineDir_ = std::filesystem::path(modulePath).parent_path();
    }
    if (runningEngineDir_.empty()) runningEngineDir_ = host.BuiltDll().parent_path();
    engineDllStamp_ = FDllWatcher::Stamp(runningEngineDir_ / "Engine.dll");
    engineImportStamp_ = FDllWatcher::Stamp(runningEngineDir_ / "EngineDll.lib");
}

FGameModuleHost::EReloadResult FGameModuleHost::ReloadIfChanged(EditorEngine& editor) {
    if (!editor.reloadSafePoint_ || editor.playing_ || !editor.editorWorld_ || builtDll_.empty()) return EReloadResult::Unchanged;
    const auto stamp = FDllWatcher::Stamp(builtDll_);
    const auto size = FDllWatcher::Size(builtDll_);
    attemptedStamp_ = stamp; attemptedSize_ = size;
    if (!stamp || !size || (stamp == loadedStamp_ && size == loadedSize_)) return EReloadResult::Unchanged;
    const auto candidateHash = ModuleContentHash(builtDll_, stamp, size);
    if (!Owner() && editor.inactiveRejectedHash_ && (!candidateHash || candidateHash == editor.inactiveRejectedHash_)) {
        editor.ReportModuleFailure("Game module inactive. Rebuild the game module to recover; unchanged failed DLL was not retried.");
        return EReloadResult::LoadFailed;
    }
    for (auto& entry : editor.subsystemSettings_) if (entry.dirty && entry.object) {
        if (!FWorldSubsystemCollection::SaveSettings(entry.name, *entry.object)) {
            try {
                auto snapshot = FWorldSubsystemCollection::SnapshotSettings(entry.name, *entry.object);
                const auto old = editor.pendingSubsystemSettings_.find(entry.name);
                if (old != editor.pendingSubsystemSettings_.end()) for (const auto& value : old->second)
                    if (std::none_of(snapshot.begin(), snapshot.end(), [&](const auto& v) { return v.name == value.name && v.type == value.type; })) snapshot.push_back(value);
                editor.pendingSubsystemSettings_[entry.name] = std::move(snapshot);
                entry.error = "Could not save subsystem settings; edits are held in memory during reload.";
                std::fprintf(stderr, "[GameModule] Could not save %s settings; retaining edits in memory\n", entry.name.c_str());
            } catch (...) {
                entry.error = "Could not save or preserve subsystem settings; reload cancelled.";
                editor.ReportModuleFailure("Could not preserve " + entry.name + " settings; reload cancelled.");
                return EReloadResult::BuildFailed;
            }
        } else {
            entry.dirty = false;
            if (entry.recoveryComplete) editor.pendingSubsystemSettings_.erase(entry.name);
        }
    }
    ++reloadAttempts_;
    if (!Prepare(builtDll_)) {
        if (!Owner()) {
            editor.inactiveRejectedHash_ = candidateHash;
            editor.ReportModuleFailure("Game module inactive: candidate unavailable or invalid (" + LastError() + "). Rebuild the game module to recover.");
        } else editor.ReportModuleFailure("Candidate unavailable or invalid (" + LastError() + "); keeping current module.");
        return EReloadResult::LoadFailed;
    }
    attemptedStamp_ = preparedStamp_; attemptedSize_ = preparedSize_;
    if (editor.landscapeDrag_) editor.EndLandscapeDrag(false);
    editor.FinalizeShapePreview();
    std::string snapshot;
    try { snapshot = FWorldSerializer::Save(*editor.editorWorld_); }
    catch (...) { DiscardPrepared(); editor.ReportModuleFailure("Snapshot failed; reload cancelled."); return EReloadResult::BuildFailed; }
    std::unique_ptr<UWorld> recoveryWorld;
    try { recoveryWorld.reset(FWorldSerializer::LoadWithoutModule(snapshot, Owner())); }
    catch (...) { DiscardPrepared(); editor.ReportModuleFailure("Recovery world preparation failed; reload cancelled."); return EReloadResult::BuildFailed; }
    if (!recoveryWorld) { DiscardPrepared(); editor.ReportModuleFailure("Recovery world preparation failed; reload cancelled."); return EReloadResult::BuildFailed; }
    decltype(editor.PrepareRenderScene(nullptr)) recoveryScene;
    try { recoveryScene=editor.PrepareRenderScene(recoveryWorld.get()); }
    catch (...) { DiscardPrepared(); editor.ReportModuleFailure("Recovery scene preparation failed; reload cancelled."); return EReloadResult::BuildFailed; }
    const auto previousCopy = activeCopy_;
    const auto previousStamp = loadedStamp_;
    const auto previousSize = loadedSize_;
    HMODULE previousImage = previousCopy.empty() ? nullptr : LoadLibraryW(previousCopy.c_str());
    if (!previousCopy.empty() && !previousImage) {
        DiscardPrepared();
        editor.ReportModuleFailure("Could not retain previous module; reload cancelled.");
        return EReloadResult::BuildFailed;
    }
    const auto candidateCopy = preparedCopy_;
    HMODULE candidateGuard = LoadLibraryW(candidateCopy.c_str());
    if (!candidateGuard) {
        if (previousImage) FreeLibrary(previousImage);
        DiscardPrepared();
        editor.ReportModuleFailure("Could not retain candidate module; reload cancelled.");
        return EReloadResult::BuildFailed;
    }
    // Widget instances can reference actors in the outgoing world. Destroy them
    // before that world, while its module and world subsystems are still live.
    editor.WidgetApp().ClearViewport();
    editor.WidgetApp() = FWidgetApplication{};
    const auto selection = editor.RememberSelection();
    const auto eye = editor.camEye_; const float yaw = editor.camYaw_, pitch = editor.camPitch_;
    editor.CancelPendingPick();
    if (ImGui::GetCurrentContext()) ImGui::ClearDragDrop();
    editor.gridDrag_ = {};
    FlushRenderingCommands();
    editor.DetachRenderScene();
    FEditorOutliner::RestoreHidden(nullptr, {});
    editor.detailsLocked_ = false; editor.detailsLockedActor_ = nullptr;
    editor.detailsNameActor_ = editor.detailsDisplayedActor_ = nullptr;
    editor.detailsNameEditing_ = false;
    editor.activeMaterialUndoTarget_ = nullptr; editor.materialUndoCaptured_ = false;
    editor.selected_ = -1; editor.renderedWorld_ = nullptr;
    editor.editorWorld_->EndPlay();
    delete editor.editorWorld_; editor.editorWorld_ = nullptr;
    FlushRenderingCommands();
    const auto dll = builtDll_;
    editor.subsystemSettings_.clear();
    editor.subsystemSettingsLoaded_ = false;
    activeCopy_.clear(); // Keep the previous DLL available for rollback.
    Unload();
    bool loaded = false;
    std::string restoreError;
    auto clearWidgets = [&] { editor.WidgetApp().ClearViewport(); editor.WidgetApp() = FWidgetApplication{}; };
    try { loaded = ActivatePrepared(&editor.WidgetApp()); }
    catch (const std::exception& error) { restoreError = error.what(); clearWidgets(); Unload(); }
    catch (...) { restoreError = "unknown activation exception"; clearWidgets(); Unload(); }
    if (loaded) {
        bool restoreFailed = false;
        try { std::unique_ptr<UWorld> restored(FWorldSerializer::LoadForReload(snapshot));
            if(!restored) throw std::runtime_error("world restore returned no world");
            editor.SetEditorWorld(restored.release(), editor.worldName_); }
        catch (const std::exception& error) { restoreError = error.what(); restoreFailed = true; }
        catch (...) { restoreError = "unknown exception"; restoreFailed = true; }
        if (restoreFailed) { clearWidgets(); Unload(); loaded = false; }
    }
    if (!loaded) {
        const std::string reason = restoreError.empty() ? LastError() : "world restore: " + restoreError;
        editor.ReportModuleFailure("Reload failed (" + reason + "); attempting previous module.");
        editor.WidgetApp().ClearViewport(); editor.WidgetApp() = FWidgetApplication{};
        FreeLibrary(candidateGuard);
        RemoveReloadCopy(candidateCopy);
        bool rolledBack = false;
        if (previousImage) {
            auto create = GetProcAddress(previousImage, "CreateGameModule");
            HMODULE rollbackImage = create ? LoadLibraryW(previousCopy.c_str()) : nullptr;
            if (rollbackImage) {
                preparedLibrary_ = rollbackImage;
                preparedCreate_ = reinterpret_cast<void*>(create);
                preparedCopy_ = previousCopy; preparedStamp_ = previousStamp; preparedSize_ = previousSize;
                try { rolledBack = ActivatePrepared(&editor.WidgetApp()); }
                catch (...) { clearWidgets(); Unload(); }
            }
        }
        if (rolledBack) {
            try { std::unique_ptr<UWorld> restored(FWorldSerializer::LoadForReload(snapshot));
                if(!restored) throw std::runtime_error("rollback returned no world");
                editor.SetEditorWorld(restored.release(), editor.worldName_); }
            catch (...) { clearWidgets(); Unload(); rolledBack = false; }
        }
        if (!rolledBack) editor.SetEditorWorld(recoveryWorld.release(), editor.worldName_, false, std::move(recoveryScene));
        editor.RestoreSelection(selection);
        editor.camEye_ = eye; editor.camYaw_ = yaw; editor.camPitch_ = pitch;
        if (rolledBack) {
            if (previousImage) FreeLibrary(previousImage);
        } else {
            editor.WidgetApp().ClearViewport(); editor.WidgetApp() = FWidgetApplication{};
            if (previousImage) FreeLibrary(previousImage);
            RemoveReloadCopy(previousCopy);
            editor.inactiveRejectedHash_ = candidateHash;
            editor.ReportModuleFailure("Game module inactive: previous module restart failed. Rebuild the game module to recover; unknown game types are preserved in the recovery world.");
        }
        return EReloadResult::LoadFailed;
    }
    editor.RestoreSelection(selection);
    editor.camEye_ = eye; editor.camYaw_ = yaw; editor.camPitch_ = pitch;
    FreeLibrary(candidateGuard);
    if (previousImage) FreeLibrary(previousImage);
    RemoveReloadCopy(previousCopy);
    if (loaded) std::printf("[GameModule] Reloaded %s\n", dll.string().c_str());
    editor.inactiveRejectedHash_ = 0;
    editor.moduleStatus_.clear();
    return loaded ? EReloadResult::Reloaded : EReloadResult::LoadFailed;
}

void EditorEngine::PollGameModule() {
    if (!gameModule_ || !dllWatcher_.Due()) return;
    const auto engineStamp = FDllWatcher::Stamp(runningEngineDir_ / "Engine.dll");
    const auto importStamp = FDllWatcher::Stamp(runningEngineDir_ / "EngineDll.lib");
    if (!engineRestartReported_ && ((engineDllStamp_ && engineStamp && engineStamp > engineDllStamp_) ||
        (importStamp && (!engineImportStamp_ || importStamp > engineImportStamp_)))) {
        engineRestartReported_ = true;
        std::fprintf(stderr, "[GameModule] restart the editor to apply engine changes\n");
    }
    if (pendingPlayBuild_ || pendingPlayLaunch_ || buildMgr_.IsRunning()) return;
    const auto stamp = FDllWatcher::Stamp(gameModule_->BuiltDll());
    const auto size = FDllWatcher::Size(gameModule_->BuiltDll());
    if (!stamp || !size) { dllWatcher_.Stable(gameModule_->BuiltDll()); return; }
    if (HasObservedDll(stamp, size)) { dllWatcher_.Reset(); return; }
    if (!dllWatcher_.Stable(gameModule_->BuiltDll())) return;
    if (!reloadDeferred_) std::puts("[GameModule] DLL change deferred until safe point");
    reloadDeferred_ = true;
}

bool EditorEngine::CanReloadNow() const {
    return !playing_ && !pendingPlayLaunch_ && !buildMgr_.IsRunning() && !gizmoWasUsing_ &&
        (!ImGui::GetCurrentContext() || (!ImGui::IsDragDropActive() && !ImGui::IsAnyItemActive()));
}

void EditorEngine::TickEditorObjects(float dt) {
#ifndef GAME_BUILD
    const bool targetExists = editorWorld_ && selected_ >= 0 && selected_ < static_cast<int>(editorWorld_->GetScene().Actors.size()) && editorWorld_->GetScene().Actors[selected_];
    const bool simulatedGizmoDown = stressAutoGizmo_ && stressDone_ == 1 && stressGizmoStep_ > 2 && stressGizmoStep_ <= 15;
    UpdateGizmoLatch(targetExists, simulatedGizmoDown || (window_ && glfwGetMouseButton(window_, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS));
    FTickableEditorObject::TickObjects(dt);
    struct FSafePointGuard { bool& flag; explicit FSafePointGuard(bool& f) : flag(f) { flag = true; } ~FSafePointGuard() { flag = false; } } guard(reloadSafePoint_);
    if (pendingPlayBuild_ && buildMgr_.Done() && buildMgr_.Succeeded() && !FDllWatcher::Size(gameModule_->BuiltDll())) {
        pendingPlayBuild_ = false; showBuildLog_ = true;
        ReportModuleFailure(gameModule_->Owner() ? "Built DLL missing; keeping current module." : "Game module inactive: built DLL missing. Rebuild the game module to recover.");
        if (autoPlay_) glfwSetWindowShouldClose(window_, GLFW_TRUE);
    }
    if (pendingPlayBuild_ && buildMgr_.Done() && (!buildMgr_.Succeeded() || (CanReloadNow() && dllWatcher_.Stable(gameModule_->BuiltDll())))) {
        pendingPlayBuild_ = false;
        if (buildMgr_.Succeeded()) {
            const auto result = gameModule_->ReloadIfChanged(*this);
            RecordReloadAttempt(gameModule_->attemptedStamp_, gameModule_->attemptedSize_);
            if (result == FGameModuleHost::EReloadResult::Reloaded || result == FGameModuleHost::EReloadResult::Unchanged) { if (gameModule_->Owner()) moduleStatus_.clear(); std::puts("[Editor] Play build succeeded; starting PIE"); BeginPIE(); }
            else { showBuildLog_ = true; std::puts("[Editor] Play cancelled: game module reload failed"); if (autoPlay_) glfwSetWindowShouldClose(window_, GLFW_TRUE); }
        } else {
            showBuildLog_ = true; std::puts("[Editor] Play cancelled: Editor build failed");
            if (autoPlay_) glfwSetWindowShouldClose(window_, GLFW_TRUE);
        }
    }
    PollGameModule();
    if (reloadDeferred_ && !pendingPlayBuild_ && !playing_ && !FDllWatcher::Size(gameModule_->BuiltDll())) {
        reloadDeferred_ = false;
        dllWatcher_.Stable(gameModule_->BuiltDll());
        ReportModuleFailure(gameModule_->Owner() ? "Candidate unavailable; keeping current module." : "Game module inactive: candidate unavailable. Rebuild the game module to recover.");
    }
    if (reloadDeferred_ && !pendingPlayBuild_ && CanReloadNow() && dllWatcher_.Stable(gameModule_->BuiltDll())) {
        reloadDeferred_ = false;
        const auto result = gameModule_->ReloadIfChanged(*this);
        if (result == FGameModuleHost::EReloadResult::LoadFailed || result == FGameModuleHost::EReloadResult::BuildFailed) showBuildLog_ = true;
        RecordReloadAttempt(gameModule_->attemptedStamp_, gameModule_->attemptedSize_);
    }
    if (reloadTestPending_ && ++reloadTestFrames_ >= 61 && !pendingPlayBuild_ && CanReloadNow()) {
        reloadTestPending_ = false; RunReloadTestHooks();
    }
    if (autoPieOpenAwait_ && !reloadDeferred_) {
        autoPieOpenAwait_ = false;
        std::printf("[GameModule] deferred open safe point PASS\n");
        glfwSetWindowShouldClose(window_, GLFW_TRUE);
    }
    RunStressTestTick();
    RunRetryTestTick();
    if (autoPlay_ && !autoPlayTriggered_) { autoPlayTriggered_ = true; OnPlay(); OnPlay(); }
    if (autoPlay_ && playing_) {
        ++autoPlayingFrames_;
        if (autoPieOpenTest_ && autoPlayingFrames_ == 10 && gameModule_) {
            std::error_code ec;
            const auto path = gameModule_->BuiltDll();
            const auto time = std::filesystem::last_write_time(path, ec);
            if (!ec) std::filesystem::last_write_time(path, time + std::chrono::seconds(2), ec);
            reloadDeferred_ = true;
            UWorld* original = editorWorld_;
            LoadWorld("Content/Sample.world");
            const bool blocked = !ec && playing_ && editorWorld_ == original;
            OnStop();
            const bool pending = reloadDeferred_ && editorWorld_ == original;
            std::printf("[GameModule] deferred PIE world open %s\n", blocked && pending ? "PASS" : "FAILED");
            autoPieOpenAwait_ = true;
        }
        if (autoPlayingFrames_ >= autoPlayFrames_) glfwSetWindowShouldClose(window_, GLFW_TRUE);
    }
    if (pendingPlayLaunch_ && buildMgr_.Done()) {
        pendingPlayLaunch_ = false;
        if (buildMgr_.Succeeded()) {
            const bool ok = FProcess::LaunchDetached(pendingPlayExe_, pendingPlayArgs_);
            if (!ok) { std::string cleanup; DeleteEditorPlaySnapshot(std::filesystem::path(contentDir_),pendingPlaySnapshot_,cleanup); cbStatus_ = "Game build succeeded; launch FAILED."; if (!cleanup.empty()) cbStatus_ += " Snapshot cleanup failed: " + cleanup; buildMgr_.Append("[Editor] " + cbStatus_); loggedEditorStatus_=cbStatus_; }
            std::printf("[Editor] Launch game (new window): %s\n", ok ? "ok" : "FAILED");
        } else { std::string cleanup; DeleteEditorPlaySnapshot(std::filesystem::path(contentDir_),pendingPlaySnapshot_,cleanup); showBuildLog_ = true; cbStatus_ = "Game build FAILED; launch cancelled."; if (!cleanup.empty()) cbStatus_ += " Snapshot cleanup failed: " + cleanup; buildMgr_.Append("[Editor] " + cbStatus_); loggedEditorStatus_=cbStatus_; std::printf("[Editor] Play (Window) cancelled: Game build failed\n"); }
        pendingPlaySnapshot_.clear();
    }
#else
    (void)dt;
#endif
}

namespace {
    EditorEngine* gQualityEditor = nullptr;
    const char* kShading[] = { "Flat", "Gouraud", "Phong", "PBR" };
    bool SameComponentIdentity(const AActor& source, const AActor& copy) {
        if (source.name != copy.name || std::string_view(source.TypeName()) != copy.TypeName()) return false;
        const auto& a = source.Components(); const auto& b = copy.Components();
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i]->TypeName() != b[i]->TypeName()) return false;
        return true;
    }
    // Load an image file into a Material's CPU diffuse texture (used by the CPU
    // raster's SampleDiffuse). stb impl is in USkyHDRI.cpp.
    bool LoadMaterialTexture(Material& m, const std::string& path)
    {
        FlushRenderingCommands();
        int w = 0, h = 0, n = 0;
        stbi_set_flip_vertically_on_load(0);
        unsigned char* d = stbi_load(path.c_str(), &w, &h, &n, 0);
        if (!d) { std::printf("[Editor] texture load failed: %s\n", path.c_str()); return false; }
        m.texData.assign(d, d + (size_t)w * h * n);
        m.texWidth = w; m.texHeight = h; m.texChannels = n;
        m.diffuseTexPath = path;
        stbi_image_free(d);
        m.MarkRuntimeDirty();
        std::printf("[Editor] texture %s (%dx%d, %dch)\n", path.c_str(), w, h, n);
        return true;
    }
}

EditorEngine::EditorEngine() : Engine(Role::Editor)
{
    if (auto* scripts = subsystems_.Get<UScriptSubsystem>())
        scripts->SetLogSink([this](std::string_view message) {
            std::cout << "[Lua] " << message << '\n';
            buildMgr_.Append(std::string("[Lua] ") + std::string(message));
        });
}

EditorEngine::~EditorEngine()
{
    subsystemSettings_.clear();
    reloadDeferred_ = false; reloadTestPending_ = false;
    if (landscapeDrag_) EndLandscapeDrag(false);
    if (cbWatch_) FindCloseChangeNotification(static_cast<HANDLE>(cbWatch_));
    StopRenderingThread();
    FinalizeShapePreview();
    OnStop();
    if (gQualityEditor == this) gQualityEditor = nullptr;
    developerOverride_.Shutdown();
    viewportTarget_.Release();
    worldRenderer_.Shutdown();
    if (imguiReady_)
    {
        uiFrame_.Shutdown();
    }
    if (pieWorld_) { delete pieWorld_; pieWorld_ = nullptr; }
    DetachRenderScene();                     // before the active world is destroyed
    WidgetApp().ClearViewport();
    WidgetApp() = FWidgetApplication{};
    delete editorWorld_;
    if (auto* scripts = subsystems_.Get<UScriptSubsystem>()) scripts->SetLogSink({});
}

// ---------------------------------------------------------------------------
bool EditorEngine::SaveWorld()
{
    try {
        const auto stem = std::filesystem::u8path(worldName_);
        if (!hasWorldPath_ || ResolveEditorContentFolder(contentDir_, stem.parent_path()).empty()) {
            BeginWorldPathDialog(false); return false;
        }
        return WriteWorldTo(stem);
    } catch (const std::exception& e) { cbStatus_ = std::string("Could not save world: ") + e.what(); return false; }
}

bool EditorEngine::WriteWorldTo(const std::filesystem::path& stem)
{
    FinalizeShapePreview();
    namespace fs = std::filesystem;
    const fs::path folder = ResolveEditorContentFolder(contentDir_, stem.parent_path());
    if (folder.empty() || stem.filename().empty() || stem.filename() == "." || stem.filename() == "..") {
        cbStatus_ = "Invalid world path."; return false;
    }
    fs::path leaf = stem.filename(); leaf += ".world";
    const fs::path path = folder / leaf;
    if (fs::exists(path) && ResolveEditorContentEntryForShell(contentDir_, stem.parent_path() / path.filename()).empty()) {
        cbStatus_ = "Cannot save to an unsafe world path."; return false;
    }
    if (!FWorldSerializer::SaveToFile(*editorWorld_, path)) {
        const auto displayPath = path.generic_u8string();
        std::fprintf(stderr, "[Editor] Failed to save %s\n", displayPath.c_str());
        cbStatus_ = "Could not save world: " + displayPath;
        return false;
    }
    worldName_ = stem.generic_u8string();
    hasWorldPath_ = true;
    savedRevision_ = revision_;
    scriptGestureId_=0; scriptGestureScript_=nullptr;
    content_.clear();          // refresh so the new .world shows in the browser
    ScanContent();
    RememberRecentWorld(worldName_);
    std::printf("[Editor] Saved %s\n", path.string().c_str());
    return true;
}

void EditorEngine::BeginWorldPathDialog(bool creating)
{
    try {
        worldPathNew_ = creating; worldPathOverwrite_ = false;
        worldPathError_.clear();
        std::snprintf(worldPathFolder_, sizeof(worldPathFolder_), "%s", cbFolder_.c_str());
        std::snprintf(worldPathLeaf_, sizeof(worldPathLeaf_), "%s", creating ? "NewWorld" :
            std::filesystem::u8path(worldName_).filename().u8string().c_str());
        worldPathDialog_ = true;
    } catch (const std::exception& e) { worldPathDialog_ = false; worldPathError_ = std::string("Could not choose world path: ") + e.what(); cbStatus_ = worldPathError_; }
}

void EditorEngine::DrawWorldPathDialog()
{
    namespace fs = std::filesystem;
    if (worldPathDialog_) { ImGui::OpenPopup("World Path"); worldPathDialog_ = false; }
    if (!ImGui::BeginPopupModal("World Path", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if (ImGui::InputText("Folder under Content", worldPathFolder_, sizeof(worldPathFolder_))) worldPathOverwrite_ = false;
    if (ImGui::InputText("World name", worldPathLeaf_, sizeof(worldPathLeaf_))) worldPathOverwrite_ = false;
    if (!worldPathError_.empty()) ImGui::TextWrapped("%s", worldPathError_.c_str());
    bool save = ImGui::Button(worldPathOverwrite_ ? "Confirm overwrite" : "Save");
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) { savePendingAction_ = false; projectUseCurrentAfterSave_ = false; worldPathOverwrite_ = false; ImGui::CloseCurrentPopup(); }
    if (save) {
        try {
            if (worldPathNew_ && !CanReplaceWorld()) throw std::runtime_error("Cannot create a world while Play or a reload is active.");
            const fs::path folder = fs::u8path(worldPathFolder_), leaf = fs::u8path(worldPathLeaf_);
            if (leaf.empty() || leaf != leaf.filename() || leaf == "." || leaf == ".." ||
                std::string(worldPathLeaf_).find_first_of("<>:\"/\\|?*") != std::string::npos ||
                worldPathLeaf_[std::strlen(worldPathLeaf_)-1] == '.' || worldPathLeaf_[std::strlen(worldPathLeaf_)-1] == ' ')
                throw std::runtime_error("Enter a valid single world name.");
            fs::path stem = leaf;
            std::string extension = stem.extension().u8string();
            for (char& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (extension == ".world") stem.replace_extension();
            if (stem.empty()) throw std::runtime_error("Enter a world name.");
            if (ResolveEditorContentFolder(contentDir_, folder).empty()) throw std::runtime_error("Choose an existing Content folder.");
            const fs::path relative = folder / stem;
            fs::path fileName = stem; fileName += ".world";
            const fs::path target = ResolveEditorContentFolder(contentDir_, folder) / fileName;
            if (fs::exists(target) && ResolveEditorContentEntryForShell(contentDir_, folder / target.filename()).empty())
                throw std::runtime_error("Cannot overwrite an unsafe world path.");
            if (fs::exists(target) && !worldPathOverwrite_) { worldPathOverwrite_ = true; worldPathError_ = "File exists. Confirm overwrite."; }
            else {
                bool ok = false;
                if (worldPathNew_) {
                    auto world = std::make_unique<UWorld>();
                    if (FWorldSerializer::SaveToFile(*world, target)) {
                        ok = NewWorld(std::move(world), relative.generic_u8string());
                        if (ok) ScanContent();
                    }
                } else ok = WriteWorldTo(relative);
                if (ok) {
                    cbSelected_ = (relative.generic_u8string() + ".world"); cbRescan_ = true; worldPathError_.clear();
                    worldPathOverwrite_ = false; ImGui::CloseCurrentPopup();
                    if (savePendingAction_) { savePendingAction_ = false; ExecuteWorldAction(); }
                } else worldPathError_ = worldPathNew_ || cbStatus_.empty() ? "Could not save the world." : cbStatus_;
            }
        } catch (const std::exception& e) { worldPathError_ = e.what(); }
    }
    ImGui::EndPopup();
}

bool EditorEngine::OnWindowCloseRequested()
{
    FinalizeShapePreview();
    if (revision_ == savedRevision_) return true;
    RequestWorldAction(EWorldRequest::Quit);
    return false;
}

void EditorEngine::RequestWorldAction(EWorldRequest request, const std::filesystem::path& path)
{
    if (pendingWorldRequest_ != EWorldRequest::None) {
        worldPromptError_ = "Finish or cancel the current world request first.";
        cbStatus_ = worldPromptError_;
        return;
    }
    if ((request == EWorldRequest::New || request == EWorldRequest::Open) && !CanReplaceWorld()) {
        cbStatus_ = "Cannot replace the world while Play or a reload is active."; return;
    }
    FinalizeShapePreview();
    pendingWorldRequest_ = request; pendingWorldPath_ = path;
    worldPromptError_.clear();
    if (revision_ == savedRevision_) ExecuteWorldAction();
}

void EditorEngine::ExecuteWorldAction()
{
    const auto request = pendingWorldRequest_;
    const auto path = pendingWorldPath_;
    if ((request == EWorldRequest::New || request == EWorldRequest::Open) && !CanReplaceWorld()) {
        worldPromptError_ = cbStatus_ = "Cannot replace the world while Play or a reload is active.";
        pendingWorldRequest_=EWorldRequest::None; pendingWorldPath_.clear(); return;
    }
    pendingWorldRequest_ = EWorldRequest::None; pendingWorldPath_.clear();
    if (request == EWorldRequest::New) BeginWorldPathDialog(true);
    else if (request == EWorldRequest::Open) LoadWorld(path);
    else if (request == EWorldRequest::Quit) glfwSetWindowShouldClose(window_, GLFW_TRUE);
}

void EditorEngine::DrawUnsavedWorldPrompt()
{
    if (savePendingAction_) return;
    if (pendingWorldRequest_ != EWorldRequest::None && !ImGui::IsPopupOpen("Unsaved World"))
        ImGui::OpenPopup("Unsaved World");
    if (ImGui::BeginPopupModal("Unsaved World", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Save changes to the current world?");
        if (ImGui::Button("Save")) {
            if (SaveWorld()) { ExecuteWorldAction(); ImGui::CloseCurrentPopup(); }
            else if (worldPathDialog_) { savePendingAction_ = true; ImGui::CloseCurrentPopup(); }
            else worldPromptError_ = cbStatus_;
        }
        ImGui::SameLine();
        if (ImGui::Button("Don't Save")) { ExecuteWorldAction(); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) { pendingWorldRequest_ = EWorldRequest::None; pendingWorldPath_.clear(); ImGui::CloseCurrentPopup(); }
        if (!worldPromptError_.empty()) ImGui::TextWrapped("%s", worldPromptError_.c_str());
        ImGui::EndPopup();
    }
}

void EditorEngine::RebuildActorNames()
{
    actorNames_.clear();
    for (AActor* a : editorWorld_->GetScene().Actors)
    {
        std::string n = a->name;
        if (n.empty()) n = dynamic_cast<ALight*>(a) ? "Light" : (a->mesh ? "Mesh" : "Actor");
        actorNames_.push_back(n);
    }
}

void EditorEngine::SetEditorWorld(UWorld* w, const std::string& name, bool restoreUndo, std::unique_ptr<FStagedRenderScene> staged)
{
    if (!w) return;
    std::unique_ptr<UWorld> prepared(w);
    auto stagedScene=std::move(staged);
    // Undo worlds have only weak mesh references until they become active.
    // Restore before deleting the current world so an unchanged mesh can be reused.
    const auto& incoming=w->GetScene().Actors;
    const auto* current=editorWorld_ ? &editorWorld_->GetScene().Actors : nullptr;
    if (restoreUndo) for (size_t i=0;i<incoming.size();++i) {
        auto* actor=incoming[i];
        const auto& components=actor->Components();
        AActor* prior=current && i<current->size() && (*current)[i]->name==actor->name ? (*current)[i] : nullptr;
        for (size_t j=0;j<components.size();++j) if (auto* landscape=dynamic_cast<ULandscapeComponent*>(components[j].get())) {
            auto* old=prior && j<prior->Components().size() ? dynamic_cast<ULandscapeComponent*>(prior->Components()[j].get()) : nullptr;
            landscape->RestoreUndoSnapshot(old, true);
        }
    }
    prepared->InitializeSubsystems(EWorldKind::Editor);
    if(!stagedScene) stagedScene=PrepareRenderScene(prepared.get());
    CancelPendingPick();
    if (ImGui::GetCurrentContext()) ImGui::ClearDragDrop();
    gridDrag_ = {};
    if (landscapeDrag_) EndLandscapeDrag(false);
    FlushRenderingCommands();
    FinalizeShapePreview();
    detailsLocked_ = false; detailsLockedActor_ = nullptr;
    detailsNameActor_ = detailsDisplayedActor_ = nullptr; detailsNameEditing_ = false;
    detailSelectedComponent_ = nullptr;
    actorRenameActor_ = nullptr; actorRenameFocus_ = false;
    scriptValidation_.clear();
    scriptGestureId_=0; scriptGestureScript_=nullptr;
    if (playing_) OnStop();                  // leave PIE before swapping worlds
    // Viewport roots may retain actors from the editor world. Release them
    // while that world is still alive before installing the replacement.
    if (editorWorld_) WidgetApp().ClearViewport();
    CommitRenderScene(std::move(stagedScene));
    FEditorOutliner::RestoreHidden(nullptr, {});
    delete editorWorld_;
    editorWorld_ = prepared.release();
    renderedWorld_ = nullptr;
    worldName_   = name;
    RebuildActorNames();
    SetSelection(editorWorld_->GetScene().Actors.empty() ? -1 : 0);

    // Adopt the loaded world's camera into the editor fly-cam state.
    ACamera& cam = editorWorld_->GetCamera();
    camEye_   = cam.eye;
    camYaw_   = cam.yaw;
    camPitch_ = cam.pitch;

}

FEditorSelectionMemo EditorEngine::RememberSelection() const {
    FEditorSelectionMemo memo;
    if (!editorWorld_) return memo;
    const auto& actors = editorWorld_->GetScene().Actors;
    if (selected_ >= 0 && static_cast<size_t>(selected_) < actors.size()) { memo.selectedNames.push_back(actors[selected_]->name); memo.selectedIndex = selected_; }
    for (size_t i=0; i<actors.size(); ++i) if (FEditorOutliner::IsActorHidden(actors[i])) { memo.hiddenNames.push_back(actors[i]->name); memo.hiddenIndices.push_back(static_cast<int>(i)); }
    memo.detailsLocked = detailsLocked_ && detailsLockedActor_;
    if (memo.detailsLocked) {
        memo.detailsTarget = detailsLockedActor_->name;
        auto it=std::find(actors.begin(), actors.end(), detailsLockedActor_);
        if (it!=actors.end()) memo.detailsIndex=static_cast<int>(it-actors.begin());
    }
    return memo;
}
void EditorEngine::RestoreSelection(const FEditorSelectionMemo& memo) {
    if (!editorWorld_) return;
    const auto& actors = editorWorld_->GetScene().Actors;
    SetSelection(-1);
    if (!memo.selectedNames.empty() && memo.selectedIndex >= 0 && static_cast<size_t>(memo.selectedIndex) < actors.size() && actors[memo.selectedIndex]->name == memo.selectedNames.front()) SetSelection(memo.selectedIndex);
    if (memo.detailsLocked && memo.detailsIndex >= 0 && static_cast<size_t>(memo.detailsIndex) < actors.size() && actors[memo.detailsIndex]->name == memo.detailsTarget) { detailsLocked_ = true; detailsLockedActor_ = actors[memo.detailsIndex]; }
    for (size_t i = 0; i < actors.size(); ++i) {
        if (selected_ < 0 && !memo.selectedNames.empty() && actors[i]->name == memo.selectedNames.front()) SetSelection(static_cast<int>(i));
        if (memo.detailsLocked && !detailsLockedActor_ && actors[i]->name == memo.detailsTarget) { detailsLocked_ = true; detailsLockedActor_ = actors[i]; }
    }
    FEditorOutliner::RestoreHidden(editorWorld_, memo.hiddenNames, memo.hiddenIndices);
}

void EditorEngine::ClearHistory()
{
    undoStack_.clear();
    redoStack_.clear();
    undoRevisions_.clear(); redoRevisions_.clear();
}

void EditorEngine::ReportSnapshotFailure(const char* operation, const char* detail) noexcept
{
    try { cbStatus_=std::string(operation)+" failed: "+detail; buildMgr_.Append("[Editor] "+cbStatus_); loggedEditorStatus_=cbStatus_; showBuildLog_=true; std::fprintf(stderr,"[Editor] %s\n",cbStatus_.c_str()); } catch (...) {}
}
bool EditorEngine::TryPushUndo() noexcept
{
    try { PushUndo(); return true; }
    catch (const std::exception& e) { ReportSnapshotFailure("Edit snapshot",e.what()); }
    catch (...) { ReportSnapshotFailure("Edit snapshot","unknown error"); }
    return false;
}

void EditorEngine::PushUndo()
{
    if (!editorWorld_) return;
    std::string snapshot;
    try { snapshot=FWorldSerializer::Save(*editorWorld_); }
    catch (const std::exception& e) { throw FEditorSnapshotFailure(e.what()); }
    catch (...) { throw FEditorSnapshotFailure("unknown serialization error"); }
    PushUndoSnapshot(std::move(snapshot));
}
void EditorEngine::PushUndoSnapshot(std::string snapshot)
{
    // If 64 later actions would evict the drag token, finish that gesture
    // before enforcing the normal history limit.
    if(landscapeDragUndo_ && undoStack_.size()>=64 && undoRevisions_.front()==landscapeDragUndoRevision_)
        EndLandscapeDrag(false);
    FinalizeShapePreview();
    undoStack_.reserve(undoStack_.size()+1); undoRevisions_.reserve(undoRevisions_.size()+1);
    undoRevisions_.push_back(revision_);
    revision_ = nextRevision_++;
    undoStack_.push_back(std::move(snapshot));
    // Keep one extra slot while a drag can still be cancelled.
    const size_t limit=landscapeDragUndo_ ? 65u : 64u;
    if (undoStack_.size() > limit) { undoStack_.erase(undoStack_.begin()); undoRevisions_.erase(undoRevisions_.begin()); }
    redoStack_.clear(); redoRevisions_.clear();        // a new edit forks the timeline
}

// The editor camera is local view state and must not jump on a snapshot swap.
// World render overrides are part of the snapshot and therefore undo normally.
void EditorEngine::Undo()
{
    if (playing_ || reloadDeferred_ || pendingPlayBuild_) return;
    if (undoStack_.empty() || !editorWorld_) return;
    const glm::vec3 eye = camEye_; const float yaw = camYaw_, pit = camPitch_;
    const auto selection = RememberSelection();
    std::string snapshot; std::unique_ptr<UWorld> prev;
    try { snapshot=FWorldSerializer::Save(*editorWorld_); prev.reset(FWorldSerializer::LoadForReload(undoStack_.back(), true)); if(!prev) throw std::runtime_error("could not prepare undo world"); redoStack_.reserve(redoStack_.size()+1); redoRevisions_.reserve(redoRevisions_.size()+1); }
    catch (const std::exception& e) { ReportSnapshotFailure("Undo",e.what()); return; }
    catch (...) { ReportSnapshotFailure("Undo","unknown error"); return; }
    try { SetEditorWorld(prev.release(), worldName_, true); }
    catch (const std::exception& e) { ReportSnapshotFailure("Undo",e.what()); return; }
    catch (...) { ReportSnapshotFailure("Undo","unknown error"); return; }
    redoRevisions_.push_back(revision_); redoStack_.push_back(std::move(snapshot));
    revision_ = undoRevisions_.back(); undoRevisions_.pop_back(); undoStack_.pop_back();
    RestoreSelection(selection);
    camEye_ = eye; camYaw_ = yaw; camPitch_ = pit;
}

void EditorEngine::Redo()
{
    if (playing_ || reloadDeferred_ || pendingPlayBuild_) return;
    if (redoStack_.empty() || !editorWorld_) return;
    const glm::vec3 eye = camEye_; const float yaw = camYaw_, pit = camPitch_;
    const auto selection = RememberSelection();
    std::string snapshot; std::unique_ptr<UWorld> next;
    try { snapshot=FWorldSerializer::Save(*editorWorld_); next.reset(FWorldSerializer::LoadForReload(redoStack_.back(), true)); if(!next) throw std::runtime_error("could not prepare redo world"); undoStack_.reserve(undoStack_.size()+1); undoRevisions_.reserve(undoRevisions_.size()+1); }
    catch (const std::exception& e) { ReportSnapshotFailure("Redo",e.what()); return; }
    catch (...) { ReportSnapshotFailure("Redo","unknown error"); return; }
    try { SetEditorWorld(next.release(), worldName_, true); }
    catch (const std::exception& e) { ReportSnapshotFailure("Redo",e.what()); return; }
    catch (...) { ReportSnapshotFailure("Redo","unknown error"); return; }
    undoRevisions_.push_back(revision_); undoStack_.push_back(std::move(snapshot));
    revision_ = redoRevisions_.back(); redoRevisions_.pop_back(); redoStack_.pop_back();
    RestoreSelection(selection);
    camEye_ = eye; camYaw_ = yaw; camPitch_ = pit;
}

bool EditorEngine::NewWorld(std::unique_ptr<UWorld> world, const std::string& name)
{
    if (!world || !CanReplaceWorld()) return false;
    SetEditorWorld(world.release(), name);
    hasWorldPath_ = true;
    ClearHistory();
    revision_ = nextRevision_++; savedRevision_ = revision_;
    RememberRecentWorld(worldName_);
    return true;
}

void EditorEngine::LoadWorld(const std::filesystem::path& path)
{
    if (playing_ || reloadDeferred_ || pendingPlayBuild_) return;
    try {
        std::unique_ptr<UWorld> w(FWorldSerializer::LoadEditorFile(path, proj_.defaultRenderFeatures));
        if (!w) throw std::runtime_error("cannot open world");
        const std::string worldName = EditorWorldNameFromPath(contentDir_, path).generic_u8string();
        SetEditorWorld(w.release(), worldName);
        hasWorldPath_ = EditorWorldIsContentAsset(contentDir_, path);
    } catch(const std::exception& e) { ReportSnapshotFailure("Open world",e.what()); return; }
      catch(...) { ReportSnapshotFailure("Open world","unknown error"); return; }


    ClearHistory();
    revision_ = nextRevision_++; savedRevision_ = revision_;                          // a freshly opened world starts clean
    if (hasWorldPath_) RememberRecentWorld(worldName_);
    std::printf("[Editor] Loaded %s (%d actors)\n", path.generic_u8string().c_str(),
                (int)editorWorld_->GetScene().Actors.size());
}

AActor* EditorEngine::AddGameActor(const std::string& type)
{
    const auto entries = FActorFactory::EntriesOwnedBy(gameModule_ ? gameModule_->Owner() : nullptr);
    for (const auto& entry : entries) if (entry.typeName == type) return AddActor(type.c_str(), entry.displayName, true);
    return nullptr;
}

AActor* EditorEngine::AddActor(const char* type, const std::string& name, bool gameFactory)
{
    // Spawn ~8 units in front of the editor camera so it lands in view.
    ACamera& cam = editorWorld_->GetCamera();
    glm::vec3 fwd = -cam.w;
    if (glm::length(fwd) < 0.1f) fwd = glm::vec3(0, 0, -1);
    const glm::vec3 pos = cam.eye + glm::normalize(fwd) * 8.0f;

    AActor* a = nullptr;
    std::string t = type;
    if (gameFactory) {
        try { a = FActorFactory::Create(t); }
        catch (const std::exception& error) { cbStatus_ = "Could not create " + t + ": " + error.what(); std::fprintf(stderr, "[Editor] %s\n", cbStatus_.c_str()); return nullptr; }
        catch (...) { cbStatus_ = "Could not create " + t + ": unknown exception"; std::fprintf(stderr, "[Editor] %s\n", cbStatus_.c_str()); return nullptr; }
    }
    else if ((a = CreateBasicActor(t))) {}
    else if (t == "Landscape") { a = new AActor(); a->SetMesh(new ULandscapeComponent()); }
    else if (t == "PostProcessVolume") a = new APostProcessVolume();
    else if (FActorFactory::Has(t)) a = FActorFactory::Create(t);
    else  // "Empty" / "Actor"
    {
        a = new AActor();
    }
    if (!a) return nullptr;
    std::unique_ptr<AActor> pending(a);
    std::string snapshot;
    try {
        snapshot=FWorldSerializer::Save(*editorWorld_); undoStack_.reserve(undoStack_.size()+1); undoRevisions_.reserve(undoRevisions_.size()+1); actorNames_.reserve(actorNames_.size()+1);
        a->name = name; a->SetActorLocation(pos); editorWorld_->Spawn(a);
    } catch(const std::exception& e) { ReportSnapshotFailure("Add actor",e.what()); return nullptr; }
      catch(...) { ReportSnapshotFailure("Add actor","unknown error"); return nullptr; }
    pending.release();
    PushUndoSnapshot(std::move(snapshot));
    actorNames_.push_back(name);
    SetSelection((int)editorWorld_->GetScene().Actors.size() - 1);
    return a;
}

void EditorEngine::CopySelected()
{
    if (playing_ || reloadDeferred_ || pendingPlayBuild_ || pendingPlayLaunch_) return;
    FinalizeShapePreview();
    auto& actors = editorWorld_->GetScene().Actors;
    if (selected_ < 0 || selected_ >= (int)actors.size()) return;
    UWorld container;
    container.GetScene().Actors.push_back(actors[selected_]);
    struct FBorrowedActorGuard { UScene& scene; ~FBorrowedActorGuard() { scene.Actors.clear(); } } guard{container.GetScene()};
    try { clipboard_ = FWorldSerializer::Save(container); }
    catch (const std::exception& e) { ReportSnapshotFailure("Copy",e.what()); return; }
    catch (...) { ReportSnapshotFailure("Copy","unknown error"); return; }
    std::printf("[Editor] copied '%s'\n", actors[selected_]->name.c_str());
}

void EditorEngine::PasteClipboard()
{
    if (playing_ || reloadDeferred_ || pendingPlayBuild_ || pendingPlayLaunch_) return;
    if (clipboard_.empty() || !editorWorld_) return;
    try {
        std::unique_ptr<UWorld> pasted(FWorldSerializer::LoadForReload(clipboard_));
        if (!pasted || pasted->GetScene().Actors.empty()) throw std::runtime_error("clipboard contains no actor");
        std::unique_ptr<AActor> pending(pasted->ReleaseActor(pasted->GetScene().Actors.front()));
        if (!pending) throw std::runtime_error("clipboard actor could not be released");
        FinalizeShapePreview();
        std::string snapshot=FWorldSerializer::Save(*editorWorld_);
        std::string name=pending->name.empty() ? "Actor" : pending->name;
        editorWorld_->GetScene().Actors.reserve(editorWorld_->GetScene().Actors.size()+1);
        actorNames_.reserve(actorNames_.size()+1); undoStack_.reserve(undoStack_.size()+1); undoRevisions_.reserve(undoRevisions_.size()+1);
        pending->SetActorLocation(pending->GetActorLocation()+glm::vec3(1.f,0.f,0.f));
        editorWorld_->Spawn(pending.get());
        try { PushUndoSnapshot(std::move(snapshot)); }
        catch (...) { editorWorld_->Destroy(pending.release()); throw; }
        actorNames_.push_back(std::move(name)); pending.release();
        if(landscapeDrag_) { CancelPendingPick(); selected_=static_cast<int>(editorWorld_->GetScene().Actors.size()-1); }
        else SetSelection((int)editorWorld_->GetScene().Actors.size()-1);
    } catch (const std::exception& e) { ReportSnapshotFailure("Paste",e.what()); }
      catch (...) { ReportSnapshotFailure("Paste","unknown error"); }
}

void EditorEngine::DuplicateSelected()
{
    if (playing_ || reloadDeferred_ || pendingPlayBuild_ || pendingPlayLaunch_ || !editorWorld_ || landscapeDrag_ || gizmoWasUsing_ || flying_) return;
    auto& actors = editorWorld_->GetScene().Actors;
    if (selected_ < 0 || selected_ >= static_cast<int>(actors.size())) return;
    AActor* source = actors[selected_];
    try {
        std::unique_ptr<AActor> clone(CloneActor(source));
        if (!clone) return;
        const std::string base = source->name.empty() ? "Actor" : source->name;
        int suffix = 1;
        do { clone->name = base + "_" + std::to_string(suffix++); }
        while (std::any_of(actors.begin(), actors.end(), [&](const AActor* actor) { return actor && actor->name == clone->name; }));
        USceneComponent* parent = source->RootComponent->attachParent;
        if (parent) parent->ReserveChildAttachment();
        std::string name = clone->name;
        std::string snapshot = FWorldSerializer::Save(*editorWorld_);
        actors.reserve(actors.size() + 1);
        actorNames_.reserve(actorNames_.size() + 1);
        undoStack_.reserve(undoStack_.size() + 1);
        undoRevisions_.reserve(undoRevisions_.size() + 1);
        if (parent) clone->RootComponent->AttachTo(parent);
        editorWorld_->Spawn(clone.get());
        try { PushUndoSnapshot(std::move(snapshot)); }
        catch (...) { editorWorld_->Destroy(clone.release()); throw; }
        actorNames_.push_back(std::move(name));
        clone.release();
        SetSelection(static_cast<int>(actors.size()) - 1);
    } catch (const std::exception& e) { ReportSnapshotFailure("Duplicate", e.what()); }
      catch (...) { ReportSnapshotFailure("Duplicate", "unknown error"); }
}

void EditorEngine::DeleteSelected()
{
    DeleteActorAt(selected_);
}

void EditorEngine::DeleteActorAt(int index)
{
    if (playing_ || reloadDeferred_ || pendingPlayBuild_ || pendingPlayLaunch_ || !editorWorld_) return;
    if (landscapeDrag_) EndLandscapeDrag(false);
    auto& actors = editorWorld_->GetScene().Actors;
    if (index < 0 || index >= (int)actors.size()) return;
    CancelPendingPick();
    if (!TryPushUndo()) return;

    AActor* removed = actors[index];
    if (actorRenameActor_ == removed) { actorRenameActor_ = nullptr; actorRenameFocus_ = false; }
    if (detailsLockedActor_ == removed) { detailsLocked_ = false; detailsLockedActor_ = nullptr; }
    if (detailsNameActor_ == removed) { detailsNameActor_ = nullptr; detailsNameEditing_ = false; }
    if (detailsDisplayedActor_ == removed) { detailsDisplayedActor_ = nullptr; detailSelectedComponent_ = nullptr; detailComp_ = DetailActor; scriptValidation_.clear(); }
    // Capture every surviving actor attached to a scene node owned by the
    // removed actor before changing any links. Descendants keep their parents.
    std::vector<std::pair<AActor*, glm::mat4>> children;
    for (AActor* actor : actors)
    {
        USceneComponent* parent = actor->RootComponent->attachParent;
        if (actor != removed && parent && parent->GetOwner() == removed)
            children.emplace_back(actor, actor->RootComponent->GetWorldMatrix());
    }
    for (const auto& child : children)
    {
        glm::vec3 location, rotation, scale;
        // Match the gizmo's TRS convention. Shear and reflected scales share
        // its decomposition limits; no general affine transform is stored.
        ImGuizmo::DecomposeMatrixToComponents(glm::value_ptr(child.second),
                                              &location.x, &rotation.x, &scale.x);
        child.first->RootComponent->Detach();
        child.first->SetActorLocation(location);
        child.first->SetActorRotation(rotation);
        child.first->SetActorScale(scale);
    }

    editorWorld_->Destroy(removed);
    actorNames_.erase(actorNames_.begin() + index);
    if (selected_ >= (int)actors.size()) SetSelection((int)actors.size() - 1);
}

static std::filesystem::path ExistingContentRelative(const std::filesystem::path& root, const std::filesystem::path& source)
{
    namespace fs=std::filesystem;
    const fs::path absoluteRoot=fs::absolute(root).lexically_normal(), absoluteSource=fs::absolute(source).lexically_normal();
    auto r=absoluteRoot.begin(), s=absoluteSource.begin();
    for (; r!=absoluteRoot.end(); ++r,++s)
        if (s==absoluteSource.end() || _wcsicmp(r->c_str(),s->c_str())!=0) return {};
    fs::path relative; for (; s!=absoluteSource.end(); ++s) relative/=*s;
    const auto safe=ResolveEditorContentEntryForShell(absoluteRoot,relative);
    std::error_code ec;
    return !safe.empty() && fs::equivalent(safe,absoluteSource,ec) && !ec ? relative : fs::path{};
}

namespace {
struct FEditorMeshImport {
    std::filesystem::path relative;
    std::vector<std::filesystem::path> created;
    std::string meshRef;
    UMesh* mesh = nullptr;
    bool committed = false;

    ~FEditorMeshImport() {
        if (committed || created.empty()) return;
        if (!meshRef.empty()) UMesh::InvalidateResolved(meshRef);
        std::error_code ec;
        for (auto it = created.rbegin(); it != created.rend(); ++it) std::filesystem::remove(*it, ec);
    }
};

bool IsEditorMeshImport(const std::filesystem::path& path)
{
    const auto ext = path.extension().wstring();
    return _wcsicmp(ext.c_str(), L".obj") == 0 || _wcsicmp(ext.c_str(), L".fbx") == 0 || _wcsicmp(ext.c_str(), L".mesh") == 0;
}

bool StageEditorMeshImport(const std::filesystem::path& content, const std::filesystem::path& path,
    const std::filesystem::path& destination, bool copyExisting, FEditorMeshImport& result, std::string& status)
{
    namespace fs = std::filesystem;
    status.clear();
    const auto source = fs::absolute(path).lexically_normal();
    std::string sourceRef;
    if (!IsEditorMeshImport(source) || !EditorLegacyPathFromUtf8(source.generic_u8string(), sourceRef)) {
        status = "Unsupported mesh file or path: " + source.generic_u8string();
        return false;
    }
    const auto root = fs::absolute(content).lexically_normal();
    const auto existing = ExistingContentRelative(root, source);
    const auto valid = [](const UMesh* mesh) {
        return mesh && mesh->HasValidGeometry() && !mesh->vertices.empty() && !mesh->indices.empty();
    };
    std::unique_ptr<UMesh> strictPreview;
    UMesh* preview = nullptr;
    if (existing.empty() && _wcsicmp(source.extension().c_str(), L".obj") == 0) {
        auto filter = [&](const fs::path& base, const std::string& text) {
            fs::path ignored;
            return IsEditorImportReferenceAllowed(source, base.lexically_relative(source.parent_path()), text, ignored);
        };
        struct Parts { std::vector<UMesh*> values; ~Parts() { for (auto* value : values) delete value; } } parts;
        parts.values = UObjImporter::LoadMulti(sourceRef.c_str(), filter);
        if (!parts.values.empty()) strictPreview.reset(UMesh::MergeWithSlots(parts.values));
        preview = strictPreview.get();
    } else {
        preview = UMesh::Resolve(sourceRef);
    }
    const bool previewValid = valid(preview);
    if (existing.empty()) UMesh::InvalidateResolved(sourceRef);
    if (!previewValid) {
        status = "Could not import mesh: " + source.generic_u8string();
        return false;
    }
    result.relative = existing;
    if ((copyExisting || existing.empty()) &&
        !ImportEditorContentFile(root, source, destination, result.relative, status, &result.created)) return false;
    if (!EditorLegacyPathFromUtf8((content / result.relative).generic_u8string(), result.meshRef)) {
        status = "Imported mesh path is unsupported by the renderer code page.";
        return false;
    }
    if (!result.created.empty()) UMesh::InvalidateResolved(result.meshRef);
    result.mesh = UMesh::Resolve(result.meshRef);
    if (valid(result.mesh)) return true;
    status = "Could not resolve imported mesh: " + result.relative.generic_u8string();
    return false;
}
}

void EditorEngine::ImportAsset(const std::filesystem::path& path)
{
    if (playing_) return;
    namespace fs = std::filesystem;
    try {
    if (_wcsicmp(path.extension().c_str(), L".world") == 0) { RequestWorldAction(EWorldRequest::Open, path); return; }
    FEditorMeshImport imported;
    if (!StageEditorMeshImport(fs::u8path(contentDir_), path, {}, false, imported, cbStatus_)) return;
    UMesh* mesh = imported.mesh;
    const auto stem = path.stem().u8string();

    if (!TryPushUndo()) return;

    auto a = std::make_unique<AActor>();
    a->name = stem;
    UMeshComponent* mc = new UMeshComponent();
    mc->mesh = mesh;
    mc->meshRef = imported.meshRef;
    a->SetMesh(mc);

    // Auto-frame: imported meshes keep their raw coordinates, which may be far
    // from the origin and at any scale (a downloaded model can be huge/tiny/
    // off-center -> invisible at a fixed spawn). Compute the mesh AABB and place
    // the actor so the mesh centroid lands ~8 units ahead, scaled to ~3 units.
    glm::vec3 mn(1e30f), mx(-1e30f);
    for (const Vertex& v : mesh->vertices) { mn = glm::min(mn, v.position); mx = glm::max(mx, v.position); }
    glm::vec3 center(0.0f); float scale = 1.0f;
    if (!mesh->vertices.empty())
    {
        center = (mn + mx) * 0.5f;
        const float extent = glm::max(mx.x - mn.x, glm::max(mx.y - mn.y, mx.z - mn.z));
        if (extent > 1e-4f) scale = 3.0f / extent;
    }
    ACamera& cam = editorWorld_->GetCamera();
    glm::vec3 fwd = -cam.w; if (glm::length(fwd) < 0.1f) fwd = glm::vec3(0, 0, -1);
    const glm::vec3 spawn = cam.eye + glm::normalize(fwd) * 8.0f;
    a->SetActorScale(glm::vec3(scale));
    a->SetActorLocation(spawn - center * scale);   // centroid -> spawn point

    editorWorld_->Spawn(a.get());
    a.release();
    imported.committed = true;
    actorNames_.push_back(stem);
    SetSelection((int)editorWorld_->GetScene().Actors.size() - 1);
    content_.clear(); ScanContent();          // show the newly copied asset
    std::printf("[Editor] Imported %s -> %s (%d tris, fit scale %.3g)\n",
                path.generic_u8string().c_str(), imported.meshRef.c_str(), mesh->triangleCount(), scale);
    } catch (const std::exception& e) { cbStatus_=std::string("Could not import asset: ")+e.what(); }
}

bool EditorEngine::ImportContentAsset(const std::filesystem::path& path, const std::filesystem::path& destination,
    std::filesystem::path& relative)
{
    const auto content = std::filesystem::u8path(contentDir_);
    if (!IsEditorMeshImport(path)) return ImportEditorContentFile(content, path, destination, relative, cbStatus_);
    FEditorMeshImport imported;
    if (!StageEditorMeshImport(content, path, destination, true, imported, cbStatus_)) return false;
    relative = std::move(imported.relative);
    imported.committed = true;
    return true;
}

bool EditorEngine::ReplaceMeshFromAsset(UMeshComponent& component, const std::filesystem::path& path)
{
    if (playing_ || path.empty()) return false;
    try {
        FEditorMeshImport imported;
        if (!StageEditorMeshImport(std::filesystem::u8path(contentDir_), path, {}, false, imported, cbStatus_)) return false;
        FMeshAssetRef mesh;
        mesh = imported.mesh;
        if (!TryPushUndo()) return false;
        component.mesh = std::move(mesh);
        component.meshRef = std::move(imported.meshRef);
        imported.committed = true;
        component.MarkRenderStateDirty();
        cbRescan_ = true;
        return true;
    } catch (const std::exception& e) {
        cbStatus_ = std::string("Could not apply selected mesh: ") + e.what();
        return false;
    }
}

AActor* EditorEngine::CloneActor(AActor* source, bool resetPhysics)
{
    if (!source) return nullptr;
    UWorld container;
    container.GetScene().Actors.push_back(source);
    struct FBorrowedActorGuard { UScene& scene; ~FBorrowedActorGuard() { scene.Actors.clear(); } } guard{container.GetScene()};
    auto copy = std::unique_ptr<UWorld>(FWorldSerializer::Load(FWorldSerializer::Save(container), FRenderFeatures{}, true));
    if (copy->GetScene().Actors.empty()) return nullptr;
    auto* actor = copy->GetScene().Actors.front();
    const auto& sourceComponents = source->Components(); const auto& components = actor->Components();
    const bool sameIdentity = SameComponentIdentity(*source, *actor);
    for (size_t i = 0; i < components.size(); ++i) {
        if (auto* physics = dynamic_cast<UShapeComponent*>(components[i].get())) {
            if (resetPhysics) physics->velocity = glm::vec3(0.0f);
            physics->force = glm::vec3(0.0f); physics->isGrounded = false;
        }
        if (!sameIdentity) continue;
        auto* srcMesh = dynamic_cast<UMeshComponent*>(sourceComponents[i].get());
        auto* dstMesh = dynamic_cast<UMeshComponent*>(components[i].get());
        if (!srcMesh || !dstMesh) continue;
        if (auto* landscape = dynamic_cast<ULandscapeComponent*>(dstMesh)) {
            if (auto* original = dynamic_cast<ULandscapeComponent*>(srcMesh)) landscape->ShareMeshFrom(*original);
        } else if (dstMesh->meshRef.empty()) dstMesh->mesh = srcMesh->mesh;
    }
    for (const auto& component : components)
        if (auto* landscape = dynamic_cast<ULandscapeComponent*>(component.get())) landscape->RestoreUndoSnapshot();
    return copy->ReleaseActor(actor);
}

std::unique_ptr<UWorld> EditorEngine::CopyWorldViaText(const UWorld& src)
{
    return std::unique_ptr<UWorld>(FWorldSerializer::Load(FWorldSerializer::Save(const_cast<UWorld&>(src))));
}

UWorld* EditorEngine::CopyWorld(UWorld& src, bool resetPhysics, bool undoSnapshot)
{
    (void)undoSnapshot;
    auto dst = std::unique_ptr<UWorld>(FWorldSerializer::LoadForReload(FWorldSerializer::Save(src), true));
    dst->GetCamera() = src.GetCamera();
    const auto& originals = src.GetScene().Actors;
    const auto& copies = dst->GetScene().Actors;
    for (size_t i = 0; i < copies.size(); ++i) {
        const auto& b = copies[i]->Components();
        const bool sameIdentity = originals.size() == copies.size() && originals[i] && copies[i] && SameComponentIdentity(*originals[i], *copies[i]);
        for (size_t j = 0; j < b.size(); ++j) {
            if (auto* physics = dynamic_cast<UShapeComponent*>(b[j].get())) {
                if (resetPhysics) physics->velocity = glm::vec3(0.0f);
                physics->force = glm::vec3(0.0f); physics->isGrounded = false;
            }
            if (!sameIdentity) continue;
            auto* sourceMesh = dynamic_cast<UMeshComponent*>(originals[i]->Components()[j].get());
            auto* copyMesh = dynamic_cast<UMeshComponent*>(b[j].get());
            if (!sourceMesh || !copyMesh) continue;
            if (auto* landscape = dynamic_cast<ULandscapeComponent*>(copyMesh)) {
                if (auto* sourceLandscape = dynamic_cast<ULandscapeComponent*>(sourceMesh)) landscape->ShareMeshFrom(*sourceLandscape);
            // Text snapshots and clipboard require a meshRef/descriptor to restore non-landscape meshes.
            } else if (copyMesh->meshRef.empty()) copyMesh->mesh = sourceMesh->mesh;
        }
    }
    for (auto* actor : copies) for (const auto& component : actor->Components())
        if (auto* landscape = dynamic_cast<ULandscapeComponent*>(component.get())) landscape->RestoreUndoSnapshot();
    return dst.release();
}

void EditorEngine::OnPlay()
{
    if (playing_ || reloadDeferred_ || pendingPlayBuild_ || pendingPlayLaunch_ || buildMgr_.IsRunning()) return;
    if (gameModule_) {
        const auto target = ResolvePlayTarget(FProcess::ExecutablePath());
        if (target.buildFirst) {
            pendingPlayBuild_ = true; showBuildLog_ = true;
            std::printf("[Editor] Play: building %s Editor\n", target.project.c_str());
            const auto project = (std::filesystem::path(target.sln).parent_path() / (target.project + ".vcxproj")).string();
            buildMgr_.Start(project, "Editor", "", "Config/Engine.ini", true);
            return;
        }
    }
    BeginPIE();
}

void EditorEngine::SetDemoHUD(bool enabled) {
    demoHUDEnabled_=enabled;
    if (demoHUDRoot_) { WidgetApp().RemoveFromViewport(demoHUDRoot_.get()); demoHUDRoot_.reset(); }
    if (enabled && playing_) { demoHUDRoot_=FDemoHUD::Create(); WidgetApp().AddToViewport(demoHUDRoot_); }
}

void EditorEngine::BeginPIE()
{
    if (gameModule_ && !gameModule_->Owner()) {
        ReportModuleFailure("Game module inactive. Rebuild the game module to recover before Play.");
        return;
    }
    if (playing_ || !editorWorld_) return;
    FlushRenderingCommands();
    std::unique_ptr<UWorld> candidate;
    try { candidate.reset(CopyWorld(*editorWorld_, /*resetPhysics=*/true)); }
    catch (const std::exception& e) { ReportSnapshotFailure("Play",e.what()); return; }
    catch (...) { ReportSnapshotFailure("Play","unknown error"); return; }
    if (!candidate) { ReportSnapshotFailure("Play","could not prepare play world"); return; }
    // No forced floor: bodies fall freely unless the world enables one (a Plane
    // actor with a Box collider can serve as ground).
    std::unique_ptr<FStagedRenderScene> stagedScene;
    try {
        candidate->SetScriptSubsystem(subsystems_.Get<UScriptSubsystem>());
        candidate->SetAudioSubsystem(subsystems_.Get<UAudioSubsystem>());
        candidate->SetWidgetApp(&WidgetApp());
        candidate->InitializeSubsystems(EWorldKind::PIE);
        candidate->BeginPlay();
        stagedScene=PrepareRenderScene(candidate.get());
    } catch (const std::exception& e) { ReportSnapshotFailure("Play",e.what()); return; }
    catch (...) { ReportSnapshotFailure("Play","unknown error"); return; }
    if (landscapeDrag_) EndLandscapeDrag(false);
    FinalizeShapePreview();
    CommitRenderScene(std::move(stagedScene));
    pieWorld_ = candidate.release();
    renderedWorld_ = nullptr;
    if (gQualityEditor == this) gameRS_ = FRenderQualityCVars::Read("Game");
    playing_ = true;
    SetDemoHUD(demoHUDEnabled_);
}

void EditorEngine::OnShutdown()
{
    subsystemSettings_.clear();
    subsystemSettingsLoaded_ = false;
    reloadDeferred_ = false; reloadTestPending_ = false;
    OnStop();
    if (gQualityEditor == this) gQualityEditor = nullptr;
    developerOverride_.Shutdown();
    viewportTarget_.Release();
    worldRenderer_.Shutdown();
    if (VulkanDevice() && imguiReady_) { uiFrame_.Shutdown(); imguiReady_=false; }
}

void EditorEngine::OnStop()
{
    FlushRenderingCommands();
    if (pieWorld_) {
        pieWorld_->EndPlay();
        WidgetApp().ClearViewport();
        demoHUDRoot_.reset();
        DetachRenderScene();
        delete pieWorld_;
        pieWorld_ = nullptr;
        AttachRenderScene(editorWorld_);
        renderedWorld_ = nullptr;
    }
    playing_ = false;
    if (gQualityEditor == this) gameRS_ = FRenderQualityCVars::Read("Game");
}

void EditorEngine::ProcessRequestedLevel()
{
    if (playing_ && SwitchRequestedLevel(pieWorld_,EWorldKind::PIE)) renderedWorld_=nullptr;
}

void EditorEngine::BeforeFrame()
{
    RunPendingFileDialog([](bool lua) { return lua ? FFileDialog::OpenLuaScript() : FFileDialog::OpenAsset(); });
}

void EditorEngine::RunPendingFileDialog(const FFileDialog::Queue::Picker& picker)
{
    if (!fileDialogs_.HasPending()) return;
    // The native message pump can deliver resize callbacks while it blocks.
    // Finish the previous Present before it runs, with no new image acquired.
    FlushRenderingCommands();
    fileDialogs_.Run(picker, cbStatus_);
}

FPlayTarget EditorEngine::ResolvePlayTarget(const std::filesystem::path& editorExe, bool singleExecutableGame)
{
    namespace fs = std::filesystem;
    FPlayTarget result;
    if (singleExecutableGame) { try { result.gameExe=editorExe.string(); } catch (...) {} return result; }
    const fs::path root = editorExe.parent_path().parent_path();
    FIniFile projectConfig;
    std::string project;
    std::ifstream projectStream(root / "Project.ini");
    if (projectStream) {
        std::ostringstream contents; contents << projectStream.rdbuf(); projectConfig.Parse(contents.str());
        project = projectConfig.GetString("Project", "Name", "");
        if (project.empty() || project.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) return result;
    } else {
        const std::string stem = editorExe.stem().string();
        constexpr const char* suffix = "-Editor";
        if (stem.size() <= 7 || stem.compare(stem.size() - 7, 7, suffix) != 0) return result;
        project = stem.substr(0, stem.size() - 7);
    }
    const fs::path solution = root / (project + ".sln");
    std::error_code ec;
    const bool hasSolution=fs::is_regular_file(solution, ec);
    const auto game=editorExe.parent_path() / (project + "-Game.exe");
    ec.clear();
    if (!hasSolution && !fs::is_regular_file(game,ec)) return result;
    result.buildFirst = hasSolution;
    if (hasSolution) { result.solutionPath = solution; try { result.sln = solution.string(); } catch (...) { result.sln.clear(); } }
    result.project = project;
    try { result.gameExe = game.string(); } catch (...) { result.gameExe.clear(); }
    return result;
}

bool EditorEngine::BuildProject(bool standalone)
{
    try {
    if (buildMgr_.IsRunning() || pendingPlayLaunch_ || pendingPlayBuild_ || playing_) return false;
    const auto target = ResolvePlayTarget(FProcess::ExecutablePathWide());
    if (!target.buildFirst || target.sln.empty() || target.project.empty()) {
        cbStatus_ = "Build unavailable: no generated project solution."; return false;
    }
    const auto project = (target.solutionPath.parent_path() / (target.project + ".vcxproj")).string();
    if (!std::filesystem::is_regular_file(project)) { cbStatus_ = "Build unavailable: project file missing."; return false; }
    showBuildLog_ = true; cbStatus_.clear();
    if (standalone) buildMgr_.Start(target.sln, "Game", target.project);
    else buildMgr_.Start(project, "Editor", "", "Config/Engine.ini", true);
    return true;
    } catch (const std::exception& e) { cbStatus_=std::string("Project build unavailable: ")+e.what(); return false; }
}

bool EditorEngine::BuildEngine()
{
    try {
    namespace fs = std::filesystem;
    if (buildMgr_.IsRunning() || pendingPlayLaunch_ || pendingPlayBuild_) return false;
    fs::path root = FProcess::ExecutablePathWide().parent_path().parent_path();
    std::ifstream input(root / "EngineRoot.props");
    const std::string xml((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    const std::string open = "<EngineRootDir>", close = "</EngineRootDir>";
    const auto begin = xml.find(open), end = xml.find(close, begin == std::string::npos ? 0 : begin + open.size());
    if (begin != std::string::npos && end != std::string::npos) {
        const auto value = xml.substr(begin + open.size(), end - begin - open.size());
        if (value != "$(SolutionDir)") root = fs::u8path(value);
    }
    const fs::path solution = root / "Engine.sln";
    if (!fs::is_regular_file(solution)) { cbStatus_ = "Build unavailable: linked engine solution not found."; return false; }
    showBuildLog_ = true; cbStatus_.clear(); buildMgr_.Start(solution.string(), "Debug", "Engine"); return true;
    } catch (const std::exception& e) { cbStatus_=std::string("Engine build unavailable: ")+e.what(); return false; }
}

void EditorEngine::LaunchGameProcess()
{
    try {
    if (pendingPlayLaunch_ || pendingPlayBuild_ || buildMgr_.IsRunning()) return;
    FinalizeShapePreview();
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path content=fs::absolute(fs::path(contentDir_),ec);
    if (ec) { cbStatus_="Could not resolve project Content directory: "+ec.message(); return; }
    const fs::path folder = content.parent_path() / "Saved" / "PlaySessions";
    fs::create_directories(folder, ec);
    if (ec) { cbStatus_ = "Could not create PlaySessions directory: " + ec.message(); return; }
    for (const auto& path : { folder.parent_path(), folder }) {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            cbStatus_ = "Cannot use a reparse-point PlaySessions directory."; return;
        }
    }
    const auto staleBefore = fs::file_time_type::clock::now() - std::chrono::hours(24 * 7);
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().u8string();
        if (name.rfind("session-", 0) != 0 || it->path().extension() != ".world") continue;
        const DWORD attributes=GetFileAttributesW(it->path().c_str());
        if (attributes==INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        std::error_code itemError;
        if (it->is_regular_file(itemError) && !itemError && it->last_write_time(itemError) < staleBefore && !itemError)
            fs::remove(it->path(), itemError);
    }
    static unsigned long long serial = 0;
    fs::path snapshot;
    for (int attempts = 0; attempts < 100; ++attempts) {
        const auto stamp = static_cast<unsigned long long>(std::chrono::system_clock::now().time_since_epoch().count());
        snapshot = MakePlaySnapshotPath(fs::path(contentDir_), GetCurrentProcessId(), stamp + serial++);
        if (snapshot.empty()) { cbStatus_="Could not resolve Play session snapshot path."; return; }
        HANDLE file = CreateFileW(snapshot.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) { CloseHandle(file); break; }
        snapshot.clear();
    }
    if (snapshot.empty()) { cbStatus_ = "Could not create a unique Play session snapshot."; return; }
    std::string tmp;
    if (!EditorLegacyPathFromUtf8(snapshot.generic_u8string(),tmp)) {
        std::string cleanup; DeleteEditorPlaySnapshot(content,snapshot,cleanup); cbStatus_="Play snapshot path is unsupported by the current code page."; if (!cleanup.empty()) cbStatus_ += " Snapshot cleanup failed: " + cleanup; return;
    }
    if (!FWorldSerializer::SaveToFile(*editorWorld_, snapshot)) {
        std::string cleanup; DeleteEditorPlaySnapshot(content,snapshot,cleanup);
        cbStatus_="Play (Window) cancelled: failed to save world snapshot."; if (!cleanup.empty()) cbStatus_ += " Snapshot cleanup failed: " + cleanup;
        return;
    }
    const std::string exe = FProcess::ExecutablePath();
    if (exe.empty()) { std::string cleanup; DeleteEditorPlaySnapshot(content,snapshot,cleanup); cbStatus_="Cannot resolve editor executable path."; if (!cleanup.empty()) cbStatus_ += " Snapshot cleanup failed: " + cleanup; return; }
    const std::string args = MakePlayWindowArguments(tmp, RHIBackend() == ERHIBackend::Vulkan, demoHUDEnabled_);
    const FPlayTarget target = ResolvePlayTarget(exe, singleExecutableGame_);
    if (target.buildFirst) {
        pendingPlayExe_ = target.gameExe;
        pendingPlayArgs_ = args;
        pendingPlaySnapshot_ = snapshot;
        pendingPlayLaunch_ = true;
        showBuildLog_ = true;
        buildMgr_.Start(target.sln, "Game", target.project);
        return;
    }
    if (target.gameExe.empty()) {
        std::string cleanup; DeleteEditorPlaySnapshot(content,snapshot,cleanup);
        cbStatus_ = "Play (Window) failed: no Game executable or solution was found.";
        if (!cleanup.empty()) cbStatus_ += " Snapshot cleanup failed: " + cleanup;
        buildMgr_.Append("[Editor] " + cbStatus_); loggedEditorStatus_=cbStatus_; showBuildLog_ = true;
        std::fprintf(stderr,"[Editor] %s\n",cbStatus_.c_str()); return;
    }
    const bool ok = FProcess::LaunchDetached(target.gameExe, args);
    if (!ok) { std::string cleanup; DeleteEditorPlaySnapshot(content,snapshot,cleanup); cbStatus_ = "Game launch FAILED."; if (!cleanup.empty()) cbStatus_ += " Snapshot cleanup failed: " + cleanup; buildMgr_.Append("[Editor] " + cbStatus_); loggedEditorStatus_=cbStatus_; }
    std::printf("[Editor] Launch game (new window): %s\n", ok ? "ok" : "FAILED");
    } catch (const std::exception& e) { cbStatus_=std::string("Play in Window failed: ")+e.what(); }
}

void EditorEngine::OnStartup()
{
    LoadSnapSettings();
    uiFrame_.Init(window_, VulkanDevice());
    imguiReady_ = true;

    if (VulkanDevice()) worldRenderer_.SetDevice(*VulkanDevice());
    worldRenderer_.Init();

    FRenderQualityCVars::Register("Editor");
    FRenderQualityCVars::Register("Game");
    gQualityEditor = this;
    static bool sinkRegistered = false;
    if (!sinkRegistered) {
        FConsoleManager::Get().RegisterConsoleVariableSink([] {
            if (gQualityEditor) {
                gQualityEditor->editorRS_ = FRenderQualityCVars::Read("Editor");
                if (!gQualityEditor->playing_)
                    gQualityEditor->gameRS_ = FRenderQualityCVars::Read("Game");
            }
        });
        sinkRegistered = true;
    }
    LoadRenderSettings();
    LoadEditorViewportShading();
    developerSettings_ = FDeveloperSettings::Load();
    if (VulkanDevice() && developerSettings_.legacyOverride != ELegacyRendererOverride::None) {
        std::cerr << "[Vulkan] legacy renderer override is unavailable; using the common renderer.\n";
        developerSettings_.legacyOverride = ELegacyRendererOverride::None;
    }
    if (!developerOverride_.Apply(developerSettings_.legacyOverride))
        developerSettings_.legacyOverride = developerOverride_.ActiveOverride();
    // First launch creates the canonical local file; a rejected existing file
    // remains available for diagnosis until the user changes settings.
    std::error_code developerSettingsError;
    if (!std::filesystem::exists("Config/DeveloperSettings.ini", developerSettingsError) && !developerSettingsError)
        developerSettings_.Save();
    editorWorld_ = new UWorld();
    ScanContent();
    LoadRecentWorlds();

    // Boot into the configured DefaultWorld (Project Settings) if it exists,
    // otherwise keep the newly created world empty.
    std::string def;
    { FIniFile ini; if (ini.LoadFromFile("Setting/DefaultEngine.ini")) def = ini.GetString("Startup", "DefaultWorld", ""); }
    if (!def.empty()) {
        try { const auto defPath=std::filesystem::u8path(contentDir_) / std::filesystem::u8path(def + ".world");
            std::error_code ec; if (std::filesystem::is_regular_file(defPath,ec) && !ec) LoadWorld(defPath);
        } catch (const std::exception& e) { cbStatus_=std::string("Invalid startup world: ")+e.what(); }
    }
    editorWorld_->InitializeSubsystems(EWorldKind::Editor);
    AttachRenderScene(editorWorld_);         // no-op when LoadWorld already attached it

    for (int i=1; i<__argc; ++i) {
        const std::string arg(__argv[i]);
        if (arg.rfind("--auto-throw-restore=",0)==0) testThrowDll_ = arg.substr(21);
        if (arg.rfind("--auto-missing-entry=",0)==0) testMissingDll_ = arg.substr(21);
        if (arg.rfind("--auto-invalid-dll=",0)==0) testInvalidDll_ = arg.substr(19);
        if (arg.rfind("--auto-throw-startup=",0)==0) testThrowStartupDll_ = arg.substr(21);
        if (arg.rfind("--auto-throw-registration=",0)==0) testThrowRegistrationDll_ = arg.substr(26);
        if (arg == "--auto-rollback-failure") testRollbackFailure_ = true;
        if (arg.rfind("--auto-world=",0)==0) LoadWorld(arg.substr(13));
        if (arg.rfind("--auto-add-game=",0)==0) {
            const std::string type = arg.substr(16);
            std::printf("[GameMenu] add %s %s\n", type.c_str(), AddGameActor(type) ? "PASS" : "FAILED");
        }
        if (arg == "--auto-play-after-reload") autoPlay_ = true;
        if (arg == "--auto-script-subsystem-settings") { showProjectSettings_ = true; autoScriptSettings_ = true; }
        if (arg == "--auto-pie-open-test") autoPieOpenTest_ = true;
        if (arg.rfind("--auto-play-frames=",0)==0) autoPlayFrames_ = (std::max)(1, std::atoi(arg.c_str()+19));
        if (arg.rfind("--auto-stress-a=",0)==0) stressA_ = arg.substr(16);
        if (arg.rfind("--auto-stress-b=",0)==0) stressB_ = arg.substr(16);
        if (arg.rfind("--auto-stress-cycles=",0)==0) stressCycles_ = (std::max)(0, std::atoi(arg.c_str()+21));
        if (arg == "--auto-stress-interactions") stressRequireInteractions_ = true;
        if (arg == "--auto-stress-simulate-drop") stressAutoDrop_ = true;
        if (arg == "--auto-stress-m5") { stressM5_ = true; stressRequireInteractions_ = true; stressAutoDrop_ = true; stressAutoGizmo_ = true; }
        if (arg.rfind("--auto-stress-capture-prefix=",0)==0) stressCapturePrefix_ = arg.substr(std::string("--auto-stress-capture-prefix=").size());
        if (arg.rfind("--auto-retry-rejected=",0)==0) retryBad_ = arg.substr(std::string("--auto-retry-rejected=").size());
        if (arg.rfind("--auto-retry-valid=",0)==0) retryValid_ = arg.substr(std::string("--auto-retry-valid=").size());
        if (arg == "--auto-retry-restore") retryRestoreFixture_ = true;
        if (arg == "--auto-retry-source-change") retrySourceChangeFixture_ = true;
    }
    reloadTestPending_ = !testThrowDll_.empty() || (!testMissingDll_.empty() && !testInvalidDll_.empty()) || (testRollbackFailure_ && !testThrowStartupDll_.empty());

    // OS drag-drop of .obj/.fbx/.world files -> import into the editor world.
    glfwSetDropCallback(window_, &EditorEngine::dropTrampoline);
}

void EditorEngine::LoadSnapSettings()
{
    FIniFile ini; if (!ini.LoadFromFile("Config/EditorSnap.ini")) return;
    translationSnap_=ini.GetBool("Snap","Translation",false); rotationSnap_=ini.GetBool("Snap","Rotation",false); scaleSnap_=ini.GetBool("Snap","Scale",false);
    auto step=[&](const char* key,float fallback) { const float value=ini.GetFloat("Snap",key,fallback); return std::isfinite(value) && value>0.f && value<=10000.f ? value : fallback; };
    translationSnapStep_=step("TranslationStep",.5f); rotationSnapStep_=step("RotationStep",15.f); scaleSnapStep_=step("ScaleStep",.1f);
}

void EditorEngine::SaveSnapSettings()
{
    std::error_code ec; std::filesystem::create_directories("Config",ec);
    if (ec) { cbStatus_="Could not save snap settings."; return; }
    const std::wstring path=std::filesystem::absolute("Config/EditorSnap.ini").wstring();
    const auto write=[&](const wchar_t* key, const std::wstring& value) { return WritePrivateProfileStringW(L"Snap",key,value.c_str(),path.c_str()) != FALSE; };
    if (!write(L"Translation",translationSnap_ ? L"1" : L"0") || !write(L"Rotation",rotationSnap_ ? L"1" : L"0") ||
        !write(L"Scale",scaleSnap_ ? L"1" : L"0") || !write(L"TranslationStep",std::to_wstring(translationSnapStep_)) ||
        !write(L"RotationStep",std::to_wstring(rotationSnapStep_)) || !write(L"ScaleStep",std::to_wstring(scaleSnapStep_)))
        cbStatus_="Could not save snap settings.";

}

void EditorEngine::SaveRecentWorlds()
{
    namespace fs = std::filesystem;
    const fs::path content=fs::absolute(fs::u8path(contentDir_)).lexically_normal();
    if (_wcsicmp(content.filename().c_str(),L"Content") != 0) return;
    fs::path project=content.parent_path(); if (_wcsicmp(project.filename().c_str(),L"bin")==0) project=project.parent_path();
    const fs::path folder=project / "Config";
    std::error_code ec; fs::create_directories(folder,ec);
    if (ec) { cbStatus_="Could not save recent worlds."; return; }
    std::ofstream out(folder / "EditorRecentWorlds.txt",std::ios::binary | std::ios::trunc);
    if (!out) { cbStatus_="Could not save recent worlds."; return; }
    for (const auto& world : recentWorlds_) out << world << '\n';
    if (!out) cbStatus_="Could not save recent worlds.";
}

void EditorEngine::LoadRecentWorlds()
{
    namespace fs = std::filesystem;
    recentWorlds_.clear();
    const fs::path content=fs::absolute(fs::u8path(contentDir_)).lexically_normal();
    if (_wcsicmp(content.filename().c_str(),L"Content") != 0) return;
    fs::path project=content.parent_path(); if (_wcsicmp(project.filename().c_str(),L"bin")==0) project=project.parent_path();
    std::ifstream input(project / "Config/EditorRecentWorlds.txt",std::ios::binary);
    std::string line; bool removed=false;
    while (std::getline(input,line)) {
        if (!line.empty() && line.back()=='\r') line.pop_back();
        std::string error;
        if (line.empty() || line.find_first_of("\r\n")!=std::string::npos || !ValidateEditorStartupWorld(contentDir_,line,error) ||
            std::find(recentWorlds_.begin(),recentWorlds_.end(),line)!=recentWorlds_.end() || recentWorlds_.size()>=10) { removed=true; continue; }
        recentWorlds_.push_back(line);
    }
    if (removed) SaveRecentWorlds();
}

void EditorEngine::RememberRecentWorld(const std::string& name)
{
    std::string error; if (name.empty() || name.find_first_of("\r\n")!=std::string::npos || !ValidateEditorStartupWorld(contentDir_,name,error)) return;
    recentWorlds_.erase(std::remove(recentWorlds_.begin(),recentWorlds_.end(),name),recentWorlds_.end());
    recentWorlds_.insert(recentWorlds_.begin(),name); if (recentWorlds_.size()>10) recentWorlds_.resize(10);
    SaveRecentWorlds();
}

void EditorEngine::DrawWorldPicker()
{
    static ImGuiTextFilter filter;
    if (worldPickerRequested_) { filter.Clear(); ImGui::OpenPopup("Open World"); worldPickerRequested_=false; }
    if (!ImGui::BeginPopupModal("Open World",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) return;
    filter.Draw("Search",300.f);
    ImGui::BeginChild("##worlds",ImVec2(400,250),true);
    std::filesystem::path chosen;
    for (const auto& asset : content_) if (asset.category=="World") {
        const auto name=asset.relativePath.generic_u8string(); if (!filter.PassFilter(name.c_str())) continue;
        if (ImGui::Selectable(name.c_str())) chosen=ResolveEditorContentPath(contentDir_,asset);
    }
    ImGui::EndChild();
    if (!chosen.empty()) { RequestWorldAction(EWorldRequest::Open,chosen); ImGui::CloseCurrentPopup(); }
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void EditorEngine::RunReloadTestHooks() {
    auto setFixtureSpeed = [](AActor* actor) {
        const auto* info = FindClassInfo(actor->TypeName(), EClassKind::Actor);
        if (!info || !info->fromActor) return false;
        for (const auto* prop : AllProps(actor->TypeName(), EClassKind::Actor)) if (std::string(prop->name) == "Speed" && prop->type == EPropType::Float) {
            float value = 123.f; WriteProp(*prop, info->fromActor(actor), &value); return true;
        }
        return false;
    };
    if (gameModule_ && testRollbackFailure_ && !testThrowStartupDll_.empty()) {
        const auto original = gameModule_->builtDll_;
        auto& actors = editorWorld_->GetScene().Actors;
        size_t index = 0; while (index < actors.size() && std::string(actors[index]->TypeName()) != "RotatingCube") ++index;
        bool ok = index < actors.size();
        if (ok) {
            ok = setFixtureSpeed(actors[index]) && ok;
            SetSelection(static_cast<int>(index)); actors[index]->SetActorLocation({3.25f,4.5f,5.75f});
            gameModule_->builtDll_ = testThrowStartupDll_;
            ok = gameModule_->ReloadIfChanged(*this) == FGameModuleHost::EReloadResult::LoadFailed && !gameModule_->Owner() && ok;
            const auto text = FWorldSerializer::Save(*editorWorld_);
            ok = ok && text.find("Type = RotatingCube") != std::string::npos && text.find("Speed = 123") != std::string::npos &&
                text.find("3.25 4.5 5.75") != std::string::npos && moduleStatus_.find("inactive") != std::string::npos && showBuildLog_;
            const auto attempts = gameModule_->reloadAttempts_;
            std::error_code stampError;
            const auto priorStamp = std::filesystem::last_write_time(gameModule_->builtDll_, stampError);
            if (!stampError) std::filesystem::last_write_time(gameModule_->builtDll_, priorStamp + std::chrono::seconds(2), stampError);
            ok = ok && !stampError;
            ok = ok && gameModule_->ReloadIfChanged(*this) == FGameModuleHost::EReloadResult::LoadFailed && gameModule_->reloadAttempts_ == attempts;
            BeginPIE(); ok = ok && !playing_;
            std::unique_ptr<UWorld> roundtrip(FWorldSerializer::Load(text));
            ok = ok && roundtrip && FWorldSerializer::Save(*roundtrip) == text;
            ok = ok && roundtrip && roundtrip->GetScene().Actors[index]->RootComponent->defaultSubobjectName == "Visual";
            if (roundtrip) SetEditorWorld(roundtrip.release(), worldName_);
            gameModule_->builtDll_ = original;
            ok = ok && gameModule_->ReloadIfChanged(*this) == FGameModuleHost::EReloadResult::Reloaded && gameModule_->Owner();
            auto* recovered = editorWorld_->GetScene().Actors[index];
            const auto position = recovered->GetActorLocation();
            ok = ok && std::string(recovered->TypeName()) == "RotatingCube" && recovered->unknownTypeName.empty() &&
                recovered->RootComponent->defaultSubobjectName == "Visual" && position.x == 3.25f && position.y == 4.5f && position.z == 5.75f &&
                FWorldSerializer::Save(*editorWorld_).find("Speed = 123") != std::string::npos && moduleStatus_.empty();
        }
        gameModule_->builtDll_ = original;
        observedDllStamp_ = FDllWatcher::Stamp(original); observedDllSize_ = FDllWatcher::Size(original);
        std::printf("[GameModule] inactive recovery %s\n", ok ? "PASS" : "FAILED");
        return;
    }
    if (gameModule_ && !testMissingDll_.empty() && !testInvalidDll_.empty() && !testThrowStartupDll_.empty() && !testThrowRegistrationDll_.empty()) {
        const auto original = gameModule_->builtDll_;
        auto& actors = editorWorld_->GetScene().Actors;
        size_t actorIndex = 0;
        while (actorIndex < actors.size() && std::string(actors[actorIndex]->TypeName()) != "RotatingCube") ++actorIndex;
        bool ok = actorIndex < actors.size();
        if (ok) {
            ok = setFixtureSpeed(actors[actorIndex]) && ok;
            SetSelection(static_cast<int>(actorIndex));
            actors[actorIndex]->SetActorLocation({3.25f, 4.5f, 5.75f});
            editorWorld_->BeginPlay(); // Fixture: an actor uses its world subsystem during EndPlay.
            PushUndo();
            const auto text = FWorldSerializer::Save(*editorWorld_);
            ok = ok && text.find("Speed = 123") != std::string::npos && text.find("3.25 4.5 5.75") != std::string::npos;
            const auto owner = gameModule_->Owner();
            WidgetApp().AddToViewport(std::make_shared<UButton>());
            for (const auto& path : {testInvalidDll_, testMissingDll_, testThrowStartupDll_, testThrowRegistrationDll_}) {
                gameModule_->builtDll_ = path;
                showBuildLog_ = false;
                const auto result = gameModule_->ReloadIfChanged(*this);
                const auto log = buildMgr_.Snapshot();
                const bool intact = result == FGameModuleHost::EReloadResult::LoadFailed && gameModule_->Owner() == owner &&
                    editorWorld_ && selected_ == static_cast<int>(actorIndex) && std::string(editorWorld_->GetScene().Actors[actorIndex]->TypeName()) == "RotatingCube" &&
                    editorWorld_->GetScene().Actors[actorIndex]->unknownTypeName.empty() && FWorldSerializer::Save(*editorWorld_) == text &&
                    WidgetApp().HasRoots() && !undoStack_.empty() &&
                    showBuildLog_ && !moduleStatus_.empty() && !log.empty() && log.back().find("[GameModule]") != std::string::npos;
                std::printf("[GameModule] transaction %s %s\n", path.c_str(), intact ? "PASS" : "FAILED");
                ok = ok && intact;
            }
            WidgetApp().ClearViewport();
        }
        gameModule_->builtDll_ = original;
        observedDllStamp_ = FDllWatcher::Stamp(original); observedDllSize_ = FDllWatcher::Size(original);
        std::printf("[GameModule] transaction failures %s\n", ok ? "PASS" : "FAILED");
        testMissingDll_.clear(); testInvalidDll_.clear(); testThrowStartupDll_.clear(); testThrowRegistrationDll_.clear();
        return;
    }
    if (gameModule_ && !testThrowDll_.empty()) {
        const auto original = gameModule_->builtDll_;
        std::string text = FWorldSerializer::Save(*editorWorld_);
        const auto actor = text.find("Type = RotatingCube");
        const auto mesh = actor == std::string::npos ? std::string::npos : text.find("Type = Mesh", actor);
        bool ok = mesh != std::string::npos;
        if (ok) {
            text.replace(mesh, std::string("Type = Mesh").size(), "Type = ThrowRestoreComponent");
            auto* world = FWorldSerializer::Load(text);
            if (world) SetEditorWorld(world, worldName_); else ok = false;
            const auto previousOwner = gameModule_->Owner();
            const auto previousSelection = selected_;
            const auto previousText = FWorldSerializer::Save(*editorWorld_);
            WidgetApp().AddToViewport(std::make_shared<UButton>());
            gameModule_->builtDll_ = testThrowDll_;
            ok = (gameModule_->ReloadIfChanged(*this) == FGameModuleHost::EReloadResult::LoadFailed) && ok;
            ok = ok && editorWorld_ && gameModule_->Owner() == previousOwner && selected_ == previousSelection && WidgetApp().HasRoots() &&
                FWorldSerializer::Save(*editorWorld_) == previousText;
            std::printf("[GameModule] rollback viewport roots %s\n", WidgetApp().HasRoots() ? "PASS" : "FAILED");
            WidgetApp().ClearViewport();
            gameModule_->builtDll_ = original;
            gameModule_->loadedStamp_ = 0; // Exercise a real successful reload after rollback.
            const auto retry = gameModule_->ReloadIfChanged(*this);
            ok = (retry == FGameModuleHost::EReloadResult::Reloaded) && ok;
            ok = WidgetApp().HasRoots() && ok;
            std::printf("[GameModule] successful reload viewport roots %s\n", WidgetApp().HasRoots() ? "PASS" : "FAILED");
            observedDllStamp_ = FDllWatcher::Stamp(original); observedDllSize_ = FDllWatcher::Size(original);
        }
        std::printf("[GameModule] DLL exception restoration %s\n", ok ? "PASS" : "FAILED");
    }
    if (gameModule_ && !testMissingDll_.empty() && !testInvalidDll_.empty()) {
        const auto original = gameModule_->builtDll_;
        const auto& actors = editorWorld_->GetScene().Actors;
        for (size_t i=0; i<actors.size(); ++i) if (std::string(actors[i]->TypeName()) == "RotatingCube") { SetSelection((int)i); break; }
        PushUndo();
        bool ok = selected_ >= 0;
        const auto originalModule = gameModule_->module_;
        const auto originalLibrary = gameModule_->library_;
        UWorld* const originalWorld = editorWorld_;
        for (const auto& invalid : {testMissingDll_, testInvalidDll_}) {
            gameModule_->builtDll_ = invalid;
            ok = (gameModule_->ReloadIfChanged(*this) == FGameModuleHost::EReloadResult::LoadFailed) && ok;
            ok = ok && gameModule_->module_ == originalModule && gameModule_->library_ == originalLibrary && editorWorld_ == originalWorld;
            const auto& current = editorWorld_->GetScene().Actors;
            ok = ok && selected_ >= 0 && (size_t)selected_ < current.size() && std::string(current[selected_]->TypeName()) == "RotatingCube";
            ok = ok && FWorldSerializer::Save(*editorWorld_).find("Speed = 45") != std::string::npos;
        }
        gameModule_->builtDll_ = original;
        ok = (gameModule_->ReloadIfChanged(*this) == FGameModuleHost::EReloadResult::Unchanged) && ok;
        ok = ok && selected_ >= 0 && std::string(editorWorld_->GetScene().Actors[selected_]->TypeName()) == "RotatingCube" && !undoStack_.empty();
        observedDllStamp_ = FDllWatcher::Stamp(original); observedDllSize_ = FDllWatcher::Size(original);
        std::printf("[GameModule] failure restoration %s\n", ok ? "PASS" : "FAILED");
    }

}

void EditorEngine::RunRetryTestTick() {
    if (!gameModule_ || retryBad_.empty() || retryValid_.empty()) return;
    auto fail = [&](const char* message) {
        std::fprintf(stderr, "[GameModule] rejected candidate retry FAILED: %s\n", message);
        retryBad_.clear(); glfwSetWindowShouldClose(window_, GLFW_TRUE);
    };
    auto stage = [&](const std::string& source) {
        std::error_code ec;
        auto target = gameModule_->BuiltDll();
        const auto oldTime = std::filesystem::last_write_time(target, ec);
        if (!ec) std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) std::filesystem::last_write_time(target, oldTime + std::chrono::seconds(2), ec);
        if (!ec) retryExpectedStamp_ = FDllWatcher::Stamp(target);
        return !ec && retryExpectedStamp_ != 0;
    };
    if (retryPhase_ == 0 && ++retryFrames_ >= 61) {
        if (retryRestoreFixture_) {
            std::string snapshot = FWorldSerializer::Save(*editorWorld_);
            const auto actor = snapshot.find("Type = RotatingCube");
            const auto component = actor == std::string::npos ? std::string::npos : snapshot.find("Type = Mesh", actor);
            if (component == std::string::npos) { fail("restore fixture missing"); return; }
            snapshot.replace(component, std::string("Type = Mesh").size(), "Type = ThrowRestoreComponent");
            UWorld* prepared = FWorldSerializer::Load(snapshot);
            if (!prepared) { fail("restore fixture world"); return; }
            SetEditorWorld(prepared, worldName_);
        }
        retryAttempts_ = gameModule_->reloadAttempts_;
        if (!stage(retryBad_)) { fail("stage rejected candidate"); return; }
        retryPhase_ = 1;
    } else if (retryPhase_ == 1 && gameModule_->reloadAttempts_ > retryAttempts_) {
        retryAttempts_ = gameModule_->reloadAttempts_; retryWorld_ = editorWorld_;
        retryFrames_ = 0;
        if (retrySourceChangeFixture_) {
            retryExpectedStamp_ = FDllWatcher::Stamp(gameModule_->BuiltDll());
            if (!retryExpectedStamp_ || retryExpectedStamp_ == gameModule_->attemptedStamp_) { fail("source did not change during startup"); return; }
            retryPhase_ = 3;
        } else retryPhase_ = 2;
    } else if (retryPhase_ == 2) {
        if (retryAttempts_ != gameModule_->reloadAttempts_ || retryWorld_ != editorWorld_) { fail("unchanged candidate retried"); return; }
        if (++retryFrames_ >= 240) {
            if (!stage(retryValid_)) { fail("stage changed candidate"); return; }
            retryPhase_ = 3;
        }
    } else if (retryPhase_ == 3 && gameModule_->reloadAttempts_ > retryAttempts_) {
        if (gameModule_->reloadAttempts_ != retryAttempts_ + 1 || gameModule_->LoadedStamp() != retryExpectedStamp_) { fail("changed candidate failed"); return; }
        std::puts(retrySourceChangeFixture_ ? "[GameModule] source changed during activation PASS" : "[GameModule] rejected candidate retry PASS");
        retryBad_.clear(); glfwSetWindowShouldClose(window_, GLFW_TRUE);
    }
}

void EditorEngine::RunM5StressTick() {
    if (!stressCycles_ || !gameModule_ || stressA_.empty() || stressB_.empty()) return;
    auto fail = [&](const char* reason) {
        std::fprintf(stderr, "[M5] FAILED: %s\n", reason);
        stressCycles_ = 0; glfwSetWindowShouldClose(window_, GLFW_TRUE);
    };
    auto measure = [&]() -> bool {
        FlushRenderingCommands();
        PROCESS_MEMORY_COUNTERS_EX memory{}; memory.cb = sizeof(memory);
        DWORD handles = 0;
        if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)) ||
            !GetProcessHandleCount(GetCurrentProcess(), &handles) || !VulkanDevice()) return false;
        const auto validation = VulkanValidationMessageCount();
        stressPrivateBytes_.push_back(static_cast<std::uint64_t>(memory.PrivateUsage));
        stressHandleCounts_.push_back(handles);
        std::printf("[M5] cycle=%d private_bytes=%llu handles=%lu validation=%u\n", stressDone_ + 1,
            static_cast<unsigned long long>(memory.PrivateUsage), static_cast<unsigned long>(handles), validation);
        return validation == 0;
    };
    auto finish = [&]() {
        ++stressDone_;
        std::printf("[M5] cycle=%d PASS\n", stressDone_);
        stressPhase_ = 0; stressFrames_ = 0;
        if (stressDone_ != stressCycles_) return;
        if (stressPrivateBytes_.size() != 3 || stressHandleCounts_.size() != 3) { fail("missing measurements"); return; }
        const auto bytes = std::minmax_element(stressPrivateBytes_.begin(), stressPrivateBytes_.end());
        const auto handles = std::minmax_element(stressHandleCounts_.begin(), stressHandleCounts_.end());
        if (!*bytes.first || !*handles.first || *bytes.second > *bytes.first * 1.1 || *handles.second > *handles.first * 1.1) {
            fail("private bytes or handles vary by more than 10 percent"); return;
        }
        const size_t count = undoStack_.size();
        if (count < 10) { fail("undo history lost"); return; }
        for (size_t i=0; i<count; ++i) {
            const size_t before = undoStack_.size();
            Undo();
            if (undoStack_.size() + 1 != before || selected_ < 0 ||
                editorWorld_->GetScene().Actors[selected_]->name != stressActorName_) { fail("undo history traversal"); return; }
        }
        const auto finalLocation = editorWorld_->GetScene().Actors[selected_]->GetActorLocation();
        if (glm::length(finalLocation - stressInitialLocation_) > .001f || VulkanValidationMessageCount() != 0) {
            fail("undo initial state or Vulkan validation"); return;
        }
        std::printf("[M5] undo_steps=%zu validation=0\n[M5] 20 reload stress PASS\n", count);
        stressCycles_ = 0; glfwSetWindowShouldClose(window_, GLFW_TRUE);
    };
    auto next = [&]() {
        const int cycle = stressDone_ + 1;
        if (cycle % 5 == 0) {
            BeginPIE();
            if (!playing_) { fail("PIE did not start"); return; }
            std::printf("[M5] cycle=%d PIE start\n", cycle);
            stressPhase_ = 2; stressFrames_ = 0;
        } else finish();
    };
    if (stressPhase_ == 0) {
        if (playing_ || pendingPlayBuild_ || reloadDeferred_ || ++stressFrames_ < 61) return;
        if (stressDone_ == 1 && (!stressSawGizmo_ || !stressSawDrop_)) return;
        if (stressDone_ == 0) {
            if (stressCycles_ != 20 || stressCapturePrefix_.empty() || !VulkanDevice()) { fail("invalid M5 setup"); return; }
            const auto& actors = editorWorld_->GetScene().Actors;
            for (size_t i=0; i<actors.size(); ++i) if (std::string(actors[i]->TypeName()) == "RotatingCube") { SetSelection((int)i); break; }
            if (selected_ < 0 || std::string(actors[selected_]->TypeName()) != "RotatingCube") { fail("sample not selected"); return; }
            auto* actor = actors[selected_];
            stressActorName_ = actor->name; stressComponents_ = actor->Components().size();
            stressInitialLocation_ = actor->GetActorLocation();
            detailsLocked_ = true; detailsLockedActor_ = actor;
            FEditorOutliner::RestoreHidden(editorWorld_, {"PointLight"});
            for (int i=0; i<10; ++i) { PushUndo(); actor->SetActorLocation(stressInitialLocation_ + glm::vec3(.01f * (i + 1), 0.f, 0.f)); }
            std::printf("[M5] selected=%s details=locked hidden=PointLight initial_undo=%zu\n", stressActorName_.c_str(), undoStack_.size());
        }
        std::error_code ec;
        const auto target = gameModule_->BuiltDll();
        const auto oldTime = std::filesystem::last_write_time(target, ec);
        const auto source = stressDone_ % 2 == 0 ? stressA_ : stressB_;
        if (!ec) std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) std::filesystem::last_write_time(target, oldTime + std::chrono::seconds(2), ec);
        if (ec) { fail("copying alternating DLL"); return; }
        stressExpectedStamp_ = FDllWatcher::Stamp(target);
        reloadDeferred_ = true; dllWatcher_.Reset(); stressPhase_ = 1; stressFrames_ = 0;
        std::printf("[M5] staged cycle=%d variant=%s\n", stressDone_+1, source.c_str());
    } else if (stressPhase_ == 1) {
        if (reloadDeferred_) return;
        const auto& actors = editorWorld_->GetScene().Actors;
        const auto hidden = std::find_if(actors.begin(), actors.end(), [](AActor* actor) { return actor && actor->name == "PointLight"; });
        if (gameModule_->LoadedStamp() != stressExpectedStamp_ || selected_ < 0 || static_cast<size_t>(selected_) >= actors.size() ||
            actors[selected_]->name != stressActorName_ || actors[selected_]->Components().size() != stressComponents_ ||
            detailsLockedActor_ != actors[selected_] || undoStack_.size() < 10 || hidden == actors.end() || !FEditorOutliner::IsActorHidden(*hidden)) {
            fail("reload state, selection, details, hidden actor or undo"); return;
        }
        const int cycle = stressDone_ + 1;
        if (cycle == 1 || cycle == 20) {
            stressScreenshot_ = RequestScreenshot(stressCapturePrefix_ + "-cycle" + std::to_string(cycle) + ".png");
            stressPhase_ = 3; stressFrames_ = 0;
        } else {
            if (cycle == 10 && !measure()) { fail("measurement or Vulkan validation"); return; }
            next();
        }
    } else if (stressPhase_ == 3) {
        if (++stressFrames_ < 4) return;
        std::string error;
        if (!FlushScreenshots(stressScreenshot_, error)) { fail(error.c_str()); return; }
        stressScreenshot_.reset();
        if (!measure()) { fail("measurement or Vulkan validation"); return; }
        next();
    } else if (stressPhase_ == 2) {
        if (!playing_) { fail("PIE stopped early"); return; }
        if (++stressFrames_ < 61) return;
        OnStop(); std::printf("[M5] cycle=%d PIE stop\n", stressDone_ + 1);
        finish();
    }
}

void EditorEngine::RunStressTestTick() {
    if (stressM5_) { RunM5StressTick(); return; }
    if (!stressCycles_ || !gameModule_ || stressA_.empty() || stressB_.empty()) return;
    auto fail = [&](const char* reason) {
        std::fprintf(stderr, "[GameModule] rendered stress FAILED: %s\n", reason);
        stressCycles_ = 0; glfwSetWindowShouldClose(window_, GLFW_TRUE);
    };
    if (stressPhase_ == 0) {
        if (playing_ || pendingPlayBuild_ || reloadDeferred_ || ++stressFrames_ < 61) return;
        if (stressRequireInteractions_ && stressDone_ == 1 && (!stressSawGizmo_ || !stressSawDrop_)) {
            if (!stressInteractionPrompted_) { std::puts("[GameModule] stress awaiting gizmo drag and Outliner drop"); stressInteractionPrompted_ = true; }
            return;
        }
        if (stressDone_ == 0) {
            const auto& actors = editorWorld_->GetScene().Actors;
            for (size_t i=0; i<actors.size(); ++i) if (std::string(actors[i]->TypeName()) == "RotatingCube") { SetSelection((int)i); break; }
            if (selected_ < 0 || std::string(editorWorld_->GetScene().Actors[selected_]->TypeName()) != "RotatingCube") { fail("sample not selected"); return; }
            PushUndo();
            stressActorName_ = editorWorld_->GetScene().Actors[selected_]->name;
            stressComponents_ = editorWorld_->GetScene().Actors[selected_]->Components().size();
            detailsLocked_ = true; detailsLockedActor_ = editorWorld_->GetScene().Actors[selected_];
        }
        std::error_code ec;
        const auto target = gameModule_->BuiltDll();
        const auto oldTime = std::filesystem::last_write_time(target, ec);
        const auto source = stressDone_ % 2 == 0 ? stressA_ : stressB_;
        if (!ec) std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) std::filesystem::last_write_time(target, oldTime + std::chrono::seconds(2), ec);
        if (ec) { fail("copying alternating DLL"); return; }
        stressExpectedStamp_ = FDllWatcher::Stamp(target);
        reloadDeferred_ = true; dllWatcher_.Reset(); stressPhase_ = 1; stressFrames_ = 0;
        std::printf("[GameModule] rendered stress staged %d/%d %s\n", stressDone_+1, stressCycles_, source.c_str());
    } else if (stressPhase_ == 1) {
        if (reloadDeferred_) return;
        if (gameModule_->LoadedStamp() != stressExpectedStamp_ || selected_ < 0 ||
            editorWorld_->GetScene().Actors[selected_]->name != stressActorName_ ||
            editorWorld_->GetScene().Actors[selected_]->Components().size() != stressComponents_ ||
            detailsLockedActor_ != editorWorld_->GetScene().Actors[selected_] || undoStack_.empty()) {
            fail("reload state"); return;
        }
        BeginPIE();
        if (!playing_) { fail("PIE did not start"); return; }
        stressPhase_ = 2; stressFrames_ = 0;
    } else if (stressPhase_ == 2) {
        if (!playing_) { fail("PIE stopped early"); return; }
        if (++stressFrames_ < 61) return;
        OnStop(); ++stressDone_;
        std::printf("[GameModule] rendered stress cycle %d/%d PASS\n", stressDone_, stressCycles_);
        stressPhase_ = 0; stressFrames_ = 0;
        if (stressDone_ == stressCycles_) {
            Undo();
            if (selected_ < 0 || editorWorld_->GetScene().Actors[selected_]->name != stressActorName_) { fail("undo selection"); return; }
            std::puts("[GameModule] rendered alternating stress PASS");
            stressCycles_ = 0; glfwSetWindowShouldClose(window_, GLFW_TRUE);
        }
    }
}

void EditorEngine::dropTrampoline(GLFWwindow* win, int count, const char** paths)
{
    auto* self = static_cast<EditorEngine*>(glfwGetWindowUserPointer(win));
    if (!self) return;
    self->HandleFileDrop(count,paths);
}

void EditorEngine::HandleFileDrop(int count, const char** paths)
{
    if (!paths) return;
    for (int i=0;i<count;++i) if (paths[i]) {
        try { ImportAsset(std::filesystem::u8path(paths[i])); }
        catch (const std::exception& e) { cbStatus_=std::string("Could not read dropped path: ")+e.what(); }
    }
}

void EditorEngine::ScanContent()
{
    namespace fs = std::filesystem;
    const char* dirs[] = { "Content", "bin/Content", "../bin/Content" };
    contentFolders_.clear();
    for (const char* d : dirs)
    {
        std::error_code ec;
        if (!fs::is_directory(d, ec)) continue;
        contentDir_ = d;
        content_ = DiscoverEditorContent(d);
        contentFolders_.clear();
        const fs::path root = fs::absolute(fs::path(d), ec).lexically_normal();
        if (!ec) {
            bool safeRoot = true;
            fs::path part = root.root_path();
            for (const auto& component : root.relative_path()) {
                part /= component;
                const DWORD attrs = GetFileAttributesW(part.c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) { safeRoot = false; break; }
            }
            if (safeRoot) {
                contentFolders_.push_back({});
                for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; it != end && !ec; it.increment(ec)) {
                    const DWORD attrs = GetFileAttributesW(it->path().c_str());
                    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) { it.disable_recursion_pending(); continue; }
                    if (attrs & FILE_ATTRIBUTE_DIRECTORY) contentFolders_.push_back(it->path().lexically_relative(root));
                }
                std::sort(contentFolders_.begin(), contentFolders_.end());
            }
        }
        break;                                   // first existing dir wins
    }
}

// Import external assets through the same collision-safe transaction used by the browser.
std::string EditorEngine::CopyToContent(const std::string& src)
{
    namespace fs=std::filesystem;
    try {
        if (src.empty()) return src;
        const fs::path source=fs::absolute(fs::path(src)).lexically_normal();
        std::error_code ec; if (!fs::is_regular_file(source,ec) || ec) return src;
        const fs::path root=fs::absolute(fs::u8path(contentDir_)).lexically_normal();
        fs::path relative=ExistingContentRelative(root,source);
        if (relative.empty() && !ImportEditorContentFile(root,source,{},relative,cbStatus_)) return src;
        std::string result;
        if (!EditorLegacyPathFromUtf8((fs::u8path(contentDir_)/relative).generic_u8string(),result)) {
            cbStatus_="Imported path is unsupported by the renderer code page."; return src;
        }
        return result;
    } catch (const std::exception& error) { cbStatus_=std::string("Could not import asset: ")+error.what(); return src; }
}

namespace {
bool ArchiveReferencesContent(const std::filesystem::path& root, const std::filesystem::path& entry,
    const std::string& archive)
{
    namespace fs = std::filesystem;
    constexpr std::string_view fields[] = {
        "Mesh", "Material", "Script", "ScriptUtf8", "SkyHDRI", "SkyTex", "diffuseTex", "baseColorTex",
        "normalTex", "ormTex", "emissiveTex", "displacementTex"
    };
    std::istringstream input(archive);
    std::string line;
    while (std::getline(input, line)) {
        const auto equals = line.find('=');
        if (equals == std::string::npos) continue;
        const auto first = line.find_first_not_of(" \t\r");
        const auto last = equals ? line.find_last_not_of(" \t\r", equals - 1) : std::string::npos;
        if (last == std::string::npos || first > last) continue;
        const auto key = std::string_view(line).substr(first, last - first + 1);
        if (std::find(std::begin(fields), std::end(fields), key) == std::end(fields)) continue;
        const auto value = line.find_first_not_of(" \t\r", equals + 1);
        if (value == std::string::npos) continue;
        try {
            const auto serialized = line.substr(value, line.find_last_not_of(" \t\r") - value + 1);
            auto path = key == "ScriptUtf8" ? serialized : fs::path(serialized).generic_u8string();
            if (RemapEditorContentReference(root, entry, entry, path)) return true;
        } catch (const std::system_error&) { continue; }
    }
    return false;
}
}

std::vector<std::string> EditorEngine::FindContentReferences(const std::filesystem::path& path)
{
    namespace fs = std::filesystem;
    std::vector<std::string> result;
    if (path.empty()) return result;
    try {
        const auto root = fs::u8path(contentDir_);
        auto references = [&](const std::string& text) { return ArchiveReferencesContent(root, path, text); };
        if (editorWorld_ && references(FWorldSerializer::Save(*editorWorld_))) result.push_back("Open world (including unsaved changes)");
        size_t textureReferences=0;
        auto countTexture=[&](const std::string& legacy) {
            if (legacy.empty()) return;
            try { std::string value=fs::path(legacy).generic_u8string(); if (RemapEditorContentReference(root,path,path,value)) ++textureReferences; } catch (...) {}
        };
        if (editorWorld_) for (AActor* actor : editorWorld_->GetScene().Actors) if (actor) {
            if (auto* light=dynamic_cast<ALight*>(actor)) if (auto* env=dynamic_cast<EnvironmentLightComponent*>(light->lightComp)) countTexture(env->skyTexPath);
            for (const auto& owned : actor->Components()) if (auto* mesh=dynamic_cast<UMeshComponent*>(owned.get())) if (mesh->hasMaterialOverride) {
                const auto& material=mesh->materialOverride;
                countTexture(material.diffuseTexPath); countTexture(material.normalTexPath); countTexture(material.ormTexPath);
                countTexture(material.emissiveTexPath); countTexture(material.displacementTexPath);
            }
        }
        if (textureReferences) result.push_back("Open world: " + std::to_string(textureReferences) + " texture/HDRI references need manual updates");
        std::string current=worldName_ + ".world";
        if (hasWorldPath_ && RemapEditorContentReference(root,path,path,current)) result.push_back("Open world file");
        FIniFile ini;
        if (ini.LoadFromFile("Setting/DefaultEngine.ini")) {
            std::string startup=ini.GetString("Startup","DefaultWorld","");
            if (!startup.empty()) { startup += ".world"; if (RemapEditorContentReference(root,path,path,startup)) result.push_back("Project Settings: startup world"); }
        }
        for (auto entry : UScriptWorldSubsystem::LoadSettings())
            if (RemapEditorContentReference(root,path,path,entry)) { result.push_back("Project Settings: script subsystems"); break; }
        for (const auto& asset : DiscoverEditorContent(root)) {
            if (asset.category != "World" && asset.category != "Material") continue;
            auto openPath = worldName_ + ".world";
            if (asset.category == "World" && hasWorldPath_ && RemapEditorContentReference(root, asset.relativePath, asset.relativePath, openPath)) continue;
            std::ifstream input(ResolveEditorContentPath(root,asset),std::ios::binary);
            if (!input) { result.push_back("Unreadable asset: " + asset.relativePath.generic_u8string()); continue; }
            const std::string text((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
            if (references(text)) result.push_back((asset.category=="World" ? "World: " : "Material texture reference: ") + asset.relativePath.generic_u8string());
        }
    } catch (const std::exception& e) { result.push_back(std::string("Reference scan incomplete: ") + e.what()); }
    return result;
}

void EditorEngine::QueueContentMove(const std::filesystem::path& from, const std::filesystem::path& to)
{
    try {
    if (!pendingContentFrom_.empty()) { cbStatus_ = "Finish the current Content operation first."; return; }
    if (from.empty() || to.empty() || from == to) return;
    const auto source=ResolveEditorContentEntryForShell(contentDir_,from);
    if (source.empty()) { cbStatus_ = "Invalid Content source."; return; }
    std::error_code ec;
    const bool file=std::filesystem::is_regular_file(source,ec);
    if (ec) { cbStatus_="Could not inspect Content source: "+ec.message(); return; }
    if (file) {
        auto lower=[](std::string value) { for (char& c : value) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return value; };
        if (lower(from.extension().u8string()) != lower(to.extension().u8string())) { cbStatus_ = "Changing an asset's file extension is not supported."; return; }
    }
    pendingContentFrom_=from; pendingContentTo_=to; pendingContentReferences_=FindContentReferences(from); cbStatus_.clear();
    } catch (const std::exception& e) { cbStatus_=std::string("Could not prepare Content move: ")+e.what(); }
}

bool EditorEngine::ApplyContentMove(const std::filesystem::path& from, const std::filesystem::path& to)
{
    namespace fs = std::filesystem;
    struct FScriptChange { UScriptComponent* component; fs::path path; FLuaProperties properties; };
    struct FMeshChange { UMeshComponent* component; std::string mesh, material; };
    std::vector<FScriptChange> scripts; std::vector<FMeshChange> meshes;
    std::string oldStartup; std::vector<std::string> oldSubsystems;
    bool startupWritten=false, subsystemsWritten=false, fileMoved=false, referenceUpdateStarted=false;
    auto rollbackSettings = [&] {
        std::string error;
        if (startupWritten && !SaveEditorStartupWorldOnly("Setting/DefaultEngine.ini",oldStartup,error)) cbStatus_ += " Startup settings rollback failed: " + error;
        if (subsystemsWritten && !UScriptWorldSubsystem::SaveSettings(oldSubsystems,false,error)) cbStatus_ += " Script settings rollback failed: " + error;
        startupWritten=false; subsystemsWritten=false;
    };
    try {
        if (playing_ || reloadDeferred_ || pendingPlayBuild_ || pendingPlayLaunch_) { cbStatus_ = "Wait for Play or reload to finish before moving Content."; return false; }
        const auto root = fs::u8path(contentDir_);
        for (AActor* actor : editorWorld_->GetScene().Actors) if (actor) for (const auto& owned : actor->Components()) {
            if (auto* script=dynamic_cast<UScriptComponent*>(owned.get())) {
                std::string path=script->ScriptPath().generic_u8string();
                if (RemapEditorContentReference(root,from,to,path))
                    scripts.push_back({script,NormalizeScriptProjectPath(fs::u8path(path)),script->Properties()});
            }
            if (auto* mesh=dynamic_cast<UMeshComponent*>(owned.get())) {
                std::string meshPath=fs::path(mesh->meshRef).generic_u8string(), materialPath=fs::path(mesh->materialRef).generic_u8string();
                const bool meshChanged=RemapEditorContentReference(root,from,to,meshPath);
                const bool materialChanged=RemapEditorContentReference(root,from,to,materialPath);
                if (meshChanged || materialChanged) {
                    std::string meshLegacy=mesh->meshRef, materialLegacy=mesh->materialRef;
                    if ((meshChanged && !EditorLegacyPathFromUtf8(meshPath,meshLegacy)) || (materialChanged && !EditorLegacyPathFromUtf8(materialPath,materialLegacy)))
                        throw std::runtime_error("The new asset path is unsupported by the renderer code page.");
                    meshes.push_back({mesh,meshLegacy,materialLegacy});
                }
            }
        }
        std::string world=worldName_+".world"; const bool worldChanged=hasWorldPath_ && RemapEditorContentReference(root,from,to,world);
        const auto historyRefers=[&](const std::vector<std::string>& history) {
            return std::any_of(history.begin(), history.end(), [&](const std::string& snapshot) {
                return ArchiveReferencesContent(root, from, snapshot);
            });
        };
        const bool historyChanged=historyRefers(undoStack_) || historyRefers(redoStack_);
        FIniFile ini; ini.LoadFromFile("Setting/DefaultEngine.ini");
        oldStartup=ini.GetString("Startup","DefaultWorld","");
        std::string newStartup=oldStartup.empty()?std::string():oldStartup+".world";
        const bool startupChanged=!newStartup.empty() && RemapEditorContentReference(root,from,to,newStartup);
        if (startupChanged) { fs::path stem=fs::u8path(newStartup); stem.replace_extension(); newStartup=stem.generic_u8string(); }
        oldSubsystems=UScriptWorldSubsystem::LoadSettings(); auto newSubsystems=oldSubsystems; bool subsystemsChanged=false;
        for (auto& path : newSubsystems) if (RemapEditorContentReference(root,from,to,path)) {
            std::string normalized, error; if (!UScriptWorldSubsystem::NormalizeEntry(path,normalized,error)) throw std::runtime_error(error);
            path=normalized; subsystemsChanged=true;
        }
        std::string settingError;
        fs::path moved; bool ok=false;
        if (from.parent_path()==to.parent_path()) ok=RenameEditorContentEntry(contentDir_,from,to.filename(),cbStatus_);
        else if (from.filename()==to.filename()) ok=MoveEditorContentEntry(contentDir_,from,to.parent_path(),moved,cbStatus_);
        if (!ok) return false;
        fileMoved=true;
        if (subsystemsChanged) {
            if (!UScriptWorldSubsystem::SaveSettings(newSubsystems,false,settingError)) throw std::runtime_error(settingError);
            subsystemsWritten=true;
        }
        if (startupChanged && !SaveEditorStartupWorldOnly("Setting/DefaultEngine.ini",newStartup,settingError)) {
            throw std::runtime_error("Could not update the startup world setting: " + settingError);
        }
        startupWritten=startupChanged;
        referenceUpdateStarted=true;
        FlushRenderingCommands();
        UpdateMaterialPathsAfterContentChange(from, to);
        for (const auto& change : scripts) { change.component->SetScriptPath(change.path); change.component->EditProperties()=change.properties; }
        for (const auto& change : meshes) {
            if (change.component->meshRef != change.mesh) { change.component->meshRef=change.mesh; change.component->mesh=UMesh::Resolve(change.mesh); }
            if (change.component->materialRef != change.material) { change.component->materialRef=change.material; change.component->sharedMaterial=UMaterial::Resolve(change.material); }
            change.component->MarkRenderStateDirty();
        }
        if (worldChanged) { fs::path stem=fs::u8path(world); stem.replace_extension(); worldName_=stem.generic_u8string(); }
        bool recentChanged=false;
        for (auto& recent : recentWorlds_) {
            std::string path=recent+".world";
            if (RemapEditorContentReference(root,from,to,path)) { fs::path stem=fs::u8path(path); stem.replace_extension(); recent=stem.generic_u8string(); recentChanged=true; }
        }
        if (recentChanged) SaveRecentWorlds();
        if (startupChanged) { proj_.startupWorld=newStartup; movedStartupOld_=oldStartup; movedStartupNew_=newStartup; }
        if (subsystemsChanged) refreshMovedScriptSettings_=true;
        if (worldChanged || !scripts.empty() || !meshes.empty() || historyChanged) ClearHistory();
        if (!scripts.empty() || !meshes.empty()) revision_=nextRevision_++;
        const fs::path current=fs::u8path(cbFolder_), rest=current.lexically_relative(from);
        if (current==from) cbFolder_=to.generic_u8string();
        else if (!rest.empty() && *rest.begin()!="..") cbFolder_=(to/rest).generic_u8string();
        cbSelected_=to.generic_u8string(); cbRescan_=true; cbStatus_.clear(); return true;
    } catch (const std::exception& e) {
        cbStatus_=std::string(fileMoved && referenceUpdateStarted ? "Content moved, but reference update failed: " : "Could not move Content: ")+e.what();
        if (fileMoved && !referenceUpdateStarted) {
            std::string rollbackError; fs::path restored; bool restoredFile=false;
            if (from.parent_path()==to.parent_path()) restoredFile=RenameEditorContentEntry(contentDir_,to,from.filename(),rollbackError);
            else if (from.filename()==to.filename()) restoredFile=MoveEditorContentEntry(contentDir_,to,from.parent_path(),restored,rollbackError);
            if (!restoredFile) cbStatus_ += " Asset rollback failed: " + rollbackError;
            else rollbackSettings();
        } else if (!fileMoved) rollbackSettings();
        return false;
    }
}

void EditorEngine::SetActorParent(AActor* child, AActor* parent)
{
    if (!child || child == parent) return;
    USceneComponent* newParent = parent ? parent->RootComponent : nullptr;
    if (child->RootComponent->attachParent == newParent) return;   // no-op
    // Reject cycles: the new parent must not be the child or one of its descendants.
    for (USceneComponent* p = newParent; p; p = p->attachParent)
        if (p == child->RootComponent) return;

    USceneComponent& rc = *child->RootComponent;
    glm::mat4 local = rc.GetWorldMatrix();
    if (newParent) {
        const glm::mat4& parentWorld = newParent->GetWorldMatrix();
        if (std::abs(glm::determinant(parentWorld)) < 1e-8f) { cbStatus_ = "Cannot parent under a zero-scale transform."; return; }
        local = glm::inverse(parentWorld) * local;
    }
    glm::vec3 location, rotation, scale;
    ImGuizmo::DecomposeMatrixToComponents(glm::value_ptr(local), &location.x, &rotation.x, &scale.x);
    USceneComponent candidate;
    candidate.relLocation = location; candidate.relRotation = rotation; candidate.relScale = scale;
    const glm::mat4 recomposed = candidate.GetRelativeMatrix();
    for (int column = 0; column < 4; ++column) for (int row = 0; row < 4; ++row)
        if (!std::isfinite(recomposed[column][row]) ||
            std::abs(recomposed[column][row] - local[column][row]) > 0.001f * (1.f + std::abs(local[column][row]))) {
            cbStatus_ = "Cannot preserve this transform: the new parent would introduce shear."; return;
        }
    if (newParent) newParent->ReserveChildAttachment();
    if (!TryPushUndo()) return;
    rc.AttachTo(newParent);
    rc.SetRelativeTransform(location, rotation, scale);
}

bool EditorEngine::RemoveEditorComponent(AActor& actor, UActorComponent* component)
{
    if (playing_ || !component || component->GetOwner() != &actor) return false;
    FinalizeShapePreview();
    if (!component->defaultSubobjectName.empty()) { cbStatus_ = "Constructor-created components are required by their actor."; return false; }
    const auto* light = dynamic_cast<ALight*>(&actor);
    if ((light && component == light->lightComp) ||
        (component == actor.RootComponent && component != actor.mesh && component != actor.physics)) {
        cbStatus_ = "This component is required by the actor."; return false;
    }
    struct FChildTransform { USceneComponent* child; glm::vec3 location, rotation, scale; };
    std::vector<FChildTransform> children;
    auto* scene = dynamic_cast<USceneComponent*>(component);
    USceneComponent* parent = scene ? scene->attachParent : nullptr;
    if (scene && scene != actor.RootComponent) {
        glm::mat4 parentInverse(1.f);
        if (parent) {
            if (std::abs(glm::determinant(parent->GetWorldMatrix())) < 1e-8f) { cbStatus_ = "Cannot reattach children under a zero-scale parent."; return false; }
            parentInverse = glm::inverse(parent->GetWorldMatrix());
        }
        for (auto* child : scene->children) {
            if (!child) continue;
            const glm::mat4 local = parentInverse * child->GetWorldMatrix();
            FChildTransform state{}; state.child = child;
            ImGuizmo::DecomposeMatrixToComponents(glm::value_ptr(local), &state.location.x, &state.rotation.x, &state.scale.x);
            USceneComponent candidate; candidate.relLocation=state.location; candidate.relRotation=state.rotation; candidate.relScale=state.scale;
            const auto recomposed = candidate.GetRelativeMatrix();
            for (int c=0;c<4;++c) for (int r=0;r<4;++r)
                if (!std::isfinite(recomposed[c][r]) || std::abs(recomposed[c][r]-local[c][r]) > .001f*(1.f+std::abs(local[c][r]))) {
                    cbStatus_ = "Cannot remove this component without shearing a child."; return false;
                }
            children.push_back(state);
        }
        if (parent) parent->children.reserve(parent->children.size() + children.size());
    }
    if (!TryPushUndo()) return false;
    FlushRenderingCommands();
    for (const auto& state : children) { state.child->AttachTo(parent); state.child->SetRelativeTransform(state.location, state.rotation, state.scale); }
    if (!actor.RemoveEditableComponent(component)) { cbStatus_ = "Could not remove the component."; return false; }
    detailComp_ = DetailActor; detailSelectedComponent_ = nullptr; scriptValidation_.clear(); shapePreviewTarget_ = nullptr; return true;
}

static glm::mat4 EditorCameraProjection(const ACamera& camera)
{
    return camera.orthographic
        ? glm::ortho(camera.l,camera.r,camera.b,camera.t,camera.d,camera.farDistance)
        : glm::frustum(camera.l,camera.r,camera.b,camera.t,camera.d,3000.f);
}

void FEditorViewportClient::Draw(FSceneRenderer& renderer) { engine_.RenderViewport(renderer); }
void EditorEngine::Render()
{
    if (!imguiReady_) return;
    viewportClient_.Draw(worldRenderer_);
    if (stressAutoGizmo_ && stressDone_ == 1 && stressGizmoStartX_ >= 0 && stressGizmoStep_ < 18) {
        auto& io = ImGui::GetIO();
        if (stressGizmoStep_ == 0) { glfwSetCursorPos(window_, stressGizmoStartX_, stressGizmoStartY_); io.AddMousePosEvent(stressGizmoStartX_, stressGizmoStartY_); }
        if (stressGizmoStep_ == 2) io.AddMouseButtonEvent(0, true);
        if (stressGizmoStep_ >= 4 && stressGizmoStep_ <= 10) {
            const float t = (stressGizmoStep_ - 3) / 7.f;
            const float x = stressGizmoStartX_ + (stressGizmoEndX_ - stressGizmoStartX_) * t;
            const float y = stressGizmoStartY_ + (stressGizmoEndY_ - stressGizmoStartY_) * t;
            glfwSetCursorPos(window_, x, y); io.AddMousePosEvent(x, y);
        }
        if (stressGizmoStep_ == 15) io.AddMouseButtonEvent(0, false);
        ++stressGizmoStep_;
    }
    // Test input is queued one frame at a time, exercising the real ImGui
    // drag source, payload, and drop target rather than calling reparent directly.
    if (stressAutoDrop_ && stressDone_ == 1 && stressSawGizmo_ && (!stressAutoGizmo_ || stressGizmoStep_ >= 18) && !stressSawDrop_ &&
        stressSourceX_ >= 0 && stressTargetX_ >= 0 && stressDropStep_ < 18) {
        auto& io = ImGui::GetIO();
        if (stressDropStep_ == 0) { glfwSetCursorPos(window_, stressSourceX_, stressSourceY_); io.AddMousePosEvent(stressSourceX_, stressSourceY_); }
        if (stressDropStep_ == 2) io.AddMouseButtonEvent(0, true);
        if (stressDropStep_ >= 4 && stressDropStep_ <= 10) {
            const float t = (stressDropStep_ - 3) / 7.f;
            const float x = stressSourceX_ + (stressTargetX_ - stressSourceX_) * t;
            const float y = stressSourceY_ + (stressTargetY_ - stressSourceY_) * t;
            glfwSetCursorPos(window_, x, y); io.AddMousePosEvent(x, y);
        }
        if (stressDropStep_ == 15) io.AddMouseButtonEvent(0, false);
        ++stressDropStep_;
    }
    uiFrame_.BeginFrame();
    if (comparisonMode_) {
        ImGui::GetIO().Framerate=60.f;
        // NoMouse suppresses ImGui hovering but leaves MousePos available to overlays.
        ImGui::GetIO().MousePos=ImVec2(-FLT_MAX,-FLT_MAX);
    }
    ImGuiErrorRecoveryState recovery; ImGui::ErrorRecoveryStoreState(&recovery);
    try { DrawUI(); }
    catch (const FEditorSnapshotFailure& e) {
        ReportSnapshotFailure("Edit snapshot",e.what());
        ImGui::ClearActiveID();
        auto& io=ImGui::GetIO(); const bool assertions=io.ConfigErrorRecoveryEnableAssert;
        io.ConfigErrorRecoveryEnableAssert=false; ImGui::ErrorRecoveryTryToRecoverState(&recovery); io.ConfigErrorRecoveryEnableAssert=assertions;
    }
    uiFrame_.EndFrame();
    fileDialogs_.DiscardResult();
}

void EditorEngine::FilterWidgetInput(FInputSnapshot& input)
{
    const ImGuiIO& io = ImGui::GetIO();
    const bool popup = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    const bool hideOverlays = playing_ && WidgetApp().HasVisibleWidgets();
    const auto viewportWindowAt=[&](glm::vec2 pos) {
        ImGuiWindow* hovered=nullptr; ImGuiWindow* under=nullptr;
        ImGui::FindHoveredWindowEx(ImVec2(pos.x,pos.y),false,&hovered,&under);
        return viewportImageWindow_ && hovered == viewportImageWindow_;
    };
    const auto allowed=[&](glm::vec2 pos) {
        const bool image=viewportImageValid_ && pos.x>=viewportImageX_ && pos.y>=viewportImageY_ && pos.x<viewportImageX_+viewportWidth_ && pos.y<viewportImageY_+viewportHeight_;
        const bool bar=pos.x>=viewportImageX_+6.f && pos.x<viewportImageX_+viewportWidth_-6.f && pos.y>=viewportImageY_+6.f && pos.y<viewportImageY_+32.f;
        const bool stats=pos.x>=viewportStatsMin_.x && pos.x<viewportStatsMax_.x && pos.y>=viewportStatsMin_.y && pos.y<viewportStatsMax_.y;
        const bool same=pos.x==io.MousePos.x && pos.y==io.MousePos.y;
        return image && (hideOverlays || (!bar && !stats)) && !popup && viewportWindowAt(pos) && (!same || viewportAcceptsPointer_);
    };
    input.perEventPointer=true;
    for(auto& edge:input.edges) edge.pointerAllowed=allowed(edge.cursor);
    const bool pointerAllowed=allowed(input.cursor);
    const ImGuiContext& context = *ImGui::GetCurrentContext();
    const bool editorNavigationActive = io.NavActive && context.NavWindow && context.NavWindow != viewportImageWindow_;
    const bool editorItemActive = context.ActiveId && context.ActiveIdWindow && context.ActiveIdWindow != viewportImageWindow_;
    // SetKeyboardFocusHere/Tab focus is applied in the next NewFrame; treat it as pending now.
    const bool editorNavPending = context.NavMoveSubmitted || context.NavNextActivateId != 0;
    const bool editorFocusPending = (cbRenameFocus_ && contentBrowserVisible_) || resetLayout_ || editorItemActive ||
                                    editorNavPending;
    if (playing_) {
        bool ownsKeyboard = viewportImageValid_ && context.NavWindow == viewportImageWindow_ &&
            !popup && !io.WantTextInput && !input.pointerCancelled && !editorFocusPending;
        const auto clickFocus = [&](glm::vec2 pos) {
            return viewportImageValid_ && !popup && !input.pointerCancelled && viewportWindowAt(pos);
        };
        pieEscapeStops_ = false;
        bool sawEscape = false;
        bool sawClick = false;
        for (auto& edge : input.edges) {
            // ImGui commits focus from a click later in the frame. Apply that
            // click in poll order so the next key sees the new owner already.
            if (edge.mouse && edge.pressed && edge.code == GLFW_MOUSE_BUTTON_LEFT) {
                ownsKeyboard = clickFocus(edge.cursor);
                sawClick = true;
            }
            if (edge.mouse) continue;
            const bool editorTab = !edge.character && edge.code == GLFW_KEY_TAB && !WidgetApp().FocusedWidget();
            edge.keyboardAllowed = ownsKeyboard && !editorTab;
            if (!edge.character && edge.pressed && edge.code == GLFW_KEY_ESCAPE) {
                pieEscapeStops_ |= !ownsKeyboard;
                sawEscape = true;
            }
        }
        if (!sawClick && input.pressed[0]) ownsKeyboard = clickFocus(input.cursor);
        if (!sawEscape && !ownsKeyboard)
            pieEscapeStops_ = std::any_of(input.keyDowns.begin(), input.keyDowns.end(), [](const FKeyEvent& event) {
                return event.key == GLFW_KEY_ESCAPE;
            });
        FilterWidgetInputSnapshot(input, !input.edges.empty() || ownsKeyboard, pointerAllowed);
        input.finalKeyboardBlocked = !ownsKeyboard;
        return;
    }
    FilterEditorWidgetInput(input, io.WantTextInput, io.WantCaptureKeyboard, viewportFocused_, pointerAllowed,
                            editorNavigationActive, editorFocusPending);
}

void EditorEngine::FilterWorldInput(FInputState& input)
{
    if (playing_) return; // PIE eligibility was applied to each input edge before widget routing.
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput || (!viewportFocused_ && io.WantCaptureKeyboard))
        input.ClearKeyboard();
    if (!flying_)
        input.ClearMouse();
}

// ---------------------------------------------------------------------------
void EditorEngine::DrawUI()
{
    viewportImageValid_ = false;
    uiStats_ = worldRenderer_.Stats();
    FEditorMenuBar(*this).Draw();   // BeginMainMenuBar shrinks the viewport work area below
    DrawUnsavedWorldPrompt();
    DrawWorldPathDialog();
    DrawWorldPicker();
    DrawNewCppClassDialog();

    // Route destructive commands only to the panel that owns keyboard focus.
    {
        ImGuiIO& io = ImGui::GetIO();
        const bool canPlayShortcut = !io.WantTextInput && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
        if (canPlayShortcut && io.KeyAlt && !playing_ && ImGui::IsKeyPressed(ImGuiKey_P, false)) OnPlay();
        if (canPlayShortcut && playing_ && pieWorld_) {
            if (pieEscapeStops_ || (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F5, false))) OnStop();
            else if (ImGui::IsKeyPressed(ImGuiKey_Pause, false)) pieWorld_->SetPaused(!pieWorld_->IsPaused());
            else if (pieWorld_->IsPaused() && ImGui::IsKeyPressed(ImGuiKey_F10, false)) pieWorld_->RequestSingleStep();
        }
        pieEscapeStops_ = false;
        ImGuiWindow* focused = ImGui::GetCurrentContext()->NavWindow;
        auto inPanel = [&](const char* name) {
            ImGuiWindow* panel = ImGui::FindWindowByName(name);
            return focused && panel && (focused == panel || ImGui::IsWindowChildOf(focused, panel, false, false));
        };
        const bool contentFocus = showContentBrowser_ && inPanel(u8"\ue0d7 Content Browser###ContentBrowser");
        const bool sceneFocus = (showOutliner_ && inPanel(u8"\ue106 World Outliner###WorldOutliner")) ||
            (showViewport_ && (inPanel("Viewport") || inPanel("##MaximizedViewport")));
        const bool shortcuts = !playing_ && !reloadDeferred_ && !pendingPlayBuild_ && !pendingPlayLaunch_ && !landscapeDrag_ && !gizmoWasUsing_ && !flying_ &&
            !io.MouseDown[ImGuiMouseButton_Right] && !io.WantTextInput && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
        if (shortcuts && io.KeyCtrl)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Z, false)) Undo();
            if (ImGui::IsKeyPressed(ImGuiKey_Y, false)) Redo();
            if (ImGui::IsKeyPressed(ImGuiKey_S, false)) { if (io.KeyShift) BeginWorldPathDialog(false); else SaveWorld(); }
            if (ImGui::IsKeyPressed(ImGuiKey_O, false) && CanReplaceWorld()) worldPickerRequested_=true;
            if (sceneFocus && ImGui::IsKeyPressed(ImGuiKey_C, false)) CopySelected();
            if (sceneFocus && ImGui::IsKeyPressed(ImGuiKey_X, false)) { clipboard_.clear(); CopySelected(); if (!clipboard_.empty()) DeleteSelected(); }
            if (sceneFocus && ImGui::IsKeyPressed(ImGuiKey_V, false)) PasteClipboard();
            if (sceneFocus && ImGui::IsKeyPressed(ImGuiKey_D, false)) DuplicateSelected();
            if (contentFocus && ImGui::IsKeyPressed(ImGuiKey_D, false) && !cbSelected_.empty()) DuplicateContentAsset(cbSelected_);
            if (contentFocus && (ImGui::IsKeyPressed(ImGuiKey_C, false) || ImGui::IsKeyPressed(ImGuiKey_X, false))) {
                cbClipboard_ = cbSelected_; cbClipboardCut_ = ImGui::IsKeyPressed(ImGuiKey_X, false);
            }
            if (contentFocus && ImGui::IsKeyPressed(ImGuiKey_V, false) && !cbClipboard_.empty()) {
                namespace fs = std::filesystem;
                try {
                    const fs::path source = ResolveEditorContentEntryForShell(contentDir_, fs::u8path(cbClipboard_));
                    const fs::path folder = ResolveEditorContentFolder(contentDir_, fs::u8path(cbFolder_));
                    if (source.empty() || folder.empty()) cbStatus_ = "Invalid source or destination.";
                    else if (cbClipboardCut_) {
                        const fs::path sourceRelative = fs::u8path(cbClipboard_);
                        QueueContentMove(sourceRelative, fs::u8path(cbFolder_) / sourceRelative.filename());
                    } else if (!fs::is_regular_file(source)) cbStatus_ = "Only files can be copied.";
                    else {
                        fs::path copied;
                        if (CopyEditorContentEntry(contentDir_, fs::u8path(cbClipboard_), fs::u8path(cbFolder_), copied, cbStatus_))
                            { cbSelected_ = copied.generic_u8string(); cbRescan_ = true; }
                    }
                } catch (const std::exception& e) { cbStatus_ = e.what(); }
            }
        }
        if (shortcuts && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
            if (contentFocus && !cbSelected_.empty()) cbPendingDelete_ = cbSelected_;
            else if (sceneFocus) DeleteSelected();
        }
        if (shortcuts && !io.KeyCtrl && !io.KeyAlt && !io.KeySuper) {
            if (sceneFocus && !flying_ && !io.MouseDown[ImGuiMouseButton_Right]) {
                if (ImGui::IsKeyPressed(ImGuiKey_F, false) && selected_ >= 0) FocusActor(selected_);
                if (ImGui::IsKeyPressed(ImGuiKey_W, false)) gizmoOp_ = 0;
                if (ImGui::IsKeyPressed(ImGuiKey_E, false)) gizmoOp_ = 1;
                if (ImGui::IsKeyPressed(ImGuiKey_R, false)) gizmoOp_ = 2;
            }
            if (ImGui::IsKeyPressed(ImGuiKey_F2, false)) {
                if (contentFocus && !cbSelected_.empty()) {
                    cbRenamePath_ = cbSelected_; cbRenameFocus_ = true; cbSearch_[0]='\0'; cbFilter_=0;
                    std::snprintf(cbBuf_, sizeof(cbBuf_), "%s", std::filesystem::u8path(cbSelected_).filename().u8string().c_str());
                } else if (inPanel(u8"\ue106 World Outliner###WorldOutliner") && selected_ >= 0 && selected_ < static_cast<int>(actorNames_.size())) {
                    actorRenameActor_ = editorWorld_->GetScene().Actors[selected_]; actorRenameFocus_ = true;
                    std::snprintf(cbBuf_, sizeof(cbBuf_), "%s", actorNames_[selected_].c_str());
                }
            }
        }
    }

    ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImGuiWindowFlags barFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings;
    const bool narrowToolbar = vp->WorkSize.x < 1100.0f;
    const ImGuiWindowFlags toolbarFlags = narrowToolbar
        ? (barFlags & ~ImGuiWindowFlags_NoScrollbar) | ImGuiWindowFlags_HorizontalScrollbar
        : barFlags;
    if (ImGui::BeginViewportSideBar("##Toolbar", vp, ImGuiDir_Up, narrowToolbar ? 60.0f : 46.0f, toolbarFlags)) FEditorToolbar(*this).Draw();
    ImGui::End();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 3));
    if (ImGui::BeginViewportSideBar("##StatusBar", vp, ImGuiDir_Down, 24.0f, barFlags))
        FEditorStatusBar(*this).Draw();
    ImGui::End();
    ImGui::PopStyleVar();

    const ImGuiID dockId = ImGui::GetID("EditorDockSpace");
    bool focusContent = false;
    if ((resetLayout_ || !ImGui::DockBuilderGetNode(dockId)) && vp->WorkSize.x > 0 && vp->WorkSize.y > 0)
    {
        resetLayout_ = false; focusContent = true;
        ImGui::DockBuilderRemoveNode(dockId);
        ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockId, vp->WorkSize);
        ImGuiID center = dockId, left, right, bottom;
        const float leftWidth=comparisonMode_ && comparisonDockLeftWidth_>0.f ? comparisonDockLeftWidth_ : 260.f;
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, std::clamp(leftWidth / vp->WorkSize.x, 0.05f, 0.45f), &left, &center);
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, std::clamp(320.f / std::max(1.f, vp->WorkSize.x - std::min(260.f, vp->WorkSize.x * 0.45f)), 0.05f, 0.45f), &right, &center);
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, std::clamp(236.f / vp->WorkSize.y, 0.05f, 0.45f), &bottom, &center);
        ImGui::DockBuilderDockWindow(u8"\ue106 World Outliner###WorldOutliner", left);
        ImGui::DockBuilderDockWindow(u8"\ue154 Details###Details", right);
        ImGui::DockBuilderDockWindow("Viewport", center);
        if (ImGuiDockNode* node = ImGui::DockBuilderGetNode(center)) node->LocalFlags |= ImGuiDockNodeFlags_NoTabBar;
        ImGui::DockBuilderDockWindow(u8"\ue0d7 Content Browser###ContentBrowser", bottom);
        ImGui::DockBuilderDockWindow(u8"\ue20a Build Log###BuildLog", bottom);
        ImGui::DockBuilderFinish(dockId);
    }
    if ((resetLayout_ || !ImGui::DockBuilderGetNode(dockId)) && (vp->WorkSize.x <= 0 || vp->WorkSize.y <= 0)) resetLayout_ = true;
    ImGui::DockSpaceOverViewport(dockId, vp);
    ImGuiWindowClass panelClass;
    panelClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoWindowMenuButton;
    if (showOutliner_) { ImGui::SetNextWindowClass(&panelClass);
        if (ImGui::Begin(u8"\ue106 World Outliner###WorldOutliner",&showOutliner_)) FEditorOutliner(*this).Draw();
        ImGui::End(); }
    viewportFocused_ = false;
    const bool maximized = viewportMaximized_;
    if (showViewport_) { ImGui::SetNextWindowClass(&panelClass);
        if (ImGui::Begin("Viewport",&showViewport_)) { if (!maximized) DrawViewport(); }
        else if (!maximized) { flying_ = false; viewportWidth_ = viewportHeight_ = 0; }
        ImGui::End(); }
    else { flying_=false; viewportWidth_=viewportHeight_=0; }
    contentBrowserVisible_=false;
    if (showContentBrowser_) { ImGui::SetNextWindowClass(&panelClass);
        if (focusContent) ImGui::SetNextWindowFocus();
        contentBrowserVisible_ = ImGui::Begin(u8"\ue0d7 Content Browser###ContentBrowser",&showContentBrowser_);
        if (contentBrowserVisible_) FEditorContentBrowser(*this).Draw();
        ImGui::End(); }
    if (shapePreviewTarget_)
    {
        const AActor* detailsActor = DetailsActor();
        if (!detailsActor || detailsActor->mesh != shapePreviewTarget_ || detailComp_ != DetailMesh)
            FinalizeShapePreview();
    }
    if (showDetails_) { ImGui::SetNextWindowClass(&panelClass);
        if (ImGui::Begin(u8"\ue154 Details###Details",&showDetails_)) FEditorDetailsPanel(*this).Draw();
        ImGui::End(); }
    if (shapePreviewTarget_ && !ImGui::IsAnyItemActive()) FinalizeShapePreview();
    if (showBuildLog_) FEditorBottomTabs(*this).Draw();
    if (showViewport_ && maximized && vp->WorkSize.x > 0 && vp->WorkSize.y > 0)
    {
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        if (ImGui::Begin("##MaximizedViewport", nullptr, ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove)) DrawViewport();
        else { flying_ = false; viewportWidth_ = viewportHeight_ = 0; }
        ImGui::End();
        ImGui::PopStyleVar();
    }
    else if (maximized) { flying_ = false; viewportWidth_ = viewportHeight_ = 0; }
    if (showRenderSettings_) DrawRenderSettings();
    if (showDeveloperSettings_)
    {
        const auto description = DescribeDeveloperSettings(developerSettings_,
            ResolveRenderFeatures(activeRS().features, activeRS().shadingModel,
                playing_ ? std::optional<int>{} : std::optional<int>{EditorViewportShading()},
                ActiveWorld().GetScene().renderOverrides).features, uiStats_.activeRayBackend);
        if (DrawDeveloperSettingsPanel(showDeveloperSettings_, developerSettings_, description))
        {
            if (VulkanDevice() && developerSettings_.legacyOverride != ELegacyRendererOverride::None) {
                std::cerr << "[Vulkan] legacy renderer override is unavailable; using the common renderer.\n";
                developerSettings_.legacyOverride = ELegacyRendererOverride::None;
            }
            if (!developerOverride_.Apply(developerSettings_.legacyOverride))
                developerSettings_.legacyOverride = developerOverride_.ActiveOverride();
            developerSettings_.Save();
        }
    }
    if (showMatEditor_) DrawMaterialEditor();
    if (showProjectSettings_) DrawProjectSettings();
    if (!cbStatus_.empty() && cbStatus_ != observedEditorStatus_) {
        observedEditorStatus_ = cbStatus_; statusToastUntil_ = ImGui::GetTime() + 5.0;
        if (loggedEditorStatus_ != cbStatus_) { buildMgr_.Append("[Editor] " + cbStatus_); loggedEditorStatus_=cbStatus_; }
    } else if (cbStatus_.empty()) { observedEditorStatus_.clear(); loggedEditorStatus_.clear(); }
    if (!cbStatus_.empty() && ImGui::GetTime() < statusToastUntil_) {
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - 12.f, vp->WorkPos.y + vp->WorkSize.y - 30.f), ImGuiCond_Always, ImVec2(1.f, 1.f));
        ImGui::SetNextWindowBgAlpha(.9f);
        if (ImGui::Begin("##EditorStatusToast", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) ImGui::TextWrapped("%s", cbStatus_.c_str());
        ImGui::End();
    }
    DrawOutputLog();
    if (showKeyboardShortcuts_) DrawKeyboardShortcuts();
    if (showDemo_) ImGui::ShowDemoWindow(&showDemo_);
}



void EditorEngine::DrawRenderSettings()
{
    ImGui::SetNextWindowSize(ImVec2(400, 320), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Render Settings", &showRenderSettings_))
    {
        // Two independent profiles: the Editor tab drives the live viewport; the
        // Game tab is what a packaged/PIE build runs (persisted to GameSettings.ini).
        ImGui::TextUnformatted("Profile:");
        ImGui::SameLine(); if (ImGui::RadioButton("Editor", rsTab_ == 0)) rsTab_ = 0;
        ImGui::SameLine(); if (ImGui::RadioButton("Game",   rsTab_ == 1)) rsTab_ = 1;
        ImGui::Separator();
        auto& overrides = ActiveWorld().GetScene().renderOverrides;
        const bool anyOverride = overrides.shadingModel.has_value() || overrides.shadows.has_value() ||
            overrides.rayTracing.has_value() || overrides.rayTracedShadows.has_value() ||
            overrides.rayTracedGI.has_value() || overrides.rayTracedReflections.has_value() ||
            overrides.rayTracedTranslucency.has_value();
        ImGui::PushID("WorldOverrides");
        if (ImGui::CollapsingHeader("World Override (this world only)", anyOverride ? ImGuiTreeNodeFlags_DefaultOpen : 0))
        {
        if (playing_) ImGui::TextDisabled("World overrides are locked during PIE");
        ImGui::BeginDisabled(playing_);
        const FRenderQuality base = activeRS();
        auto boolOverride = [&](const char* label, std::optional<bool>& option, bool fallback) {
            ImGui::PushID(label); bool enabled=option.has_value();
            if (ImGui::Checkbox("Override",&enabled)) { if(!playing_) PushUndo(); if(enabled) option=fallback; else option.reset(); }
            ImGui::SameLine(); bool value=option.value_or(fallback); ImGui::BeginDisabled(!enabled);
            if (ImGui::Checkbox(label,&value)) { if(!playing_) PushUndo(); option=value; }
            ImGui::EndDisabled(); ImGui::PopID();
        };
        boolOverride("Shadows",overrides.shadows,base.features.shadows);
        boolOverride("Ray Tracing",overrides.rayTracing,base.features.rayTracing);
        boolOverride("Ray Shadows",overrides.rayTracedShadows,base.features.rayTracedShadows);
        boolOverride("Ray GI",overrides.rayTracedGI,base.features.rayTracedGI);
        boolOverride("Ray Reflections",overrides.rayTracedReflections,base.features.rayTracedReflections);
        boolOverride("Ray Translucency",overrides.rayTracedTranslucency,base.features.rayTracedTranslucency);
        bool shadingOverride=overrides.shadingModel.has_value();
        if(ImGui::Checkbox("Override Shading",&shadingOverride)) { if(!playing_) PushUndo(); if(shadingOverride) overrides.shadingModel=playing_ ? base.shadingModel : EditorViewportShading(); else overrides.shadingModel.reset(); }
        int shading=overrides.shadingModel.value_or(base.shadingModel); ImGui::BeginDisabled(!shadingOverride);
        if(ImGui::Combo("Shading",&shading,kShading,IM_ARRAYSIZE(kShading))) { if(!playing_) PushUndo(); overrides.shadingModel=shading; } ImGui::EndDisabled();

        ImGui::EndDisabled();
        }
        ImGui::PopID();
        ImGui::Separator();
        ImGui::TextUnformatted(rsTab_ == 0 ? "Defaults: Editor profile" : "Defaults: Game profile");
        ImGui::PushID("ProfileDefaults");

        // The Editor profile edits live; the Game profile is frozen mid-play.
        const bool disabled = (rsTab_ == 1) && playing_;
        if (disabled) ImGui::TextColored(ImVec4(0.88f, 0.66f, 0.35f, 1), "PIE running -- Game settings frozen");
        ImGui::BeginDisabled(disabled);

        const char* profile = (rsTab_ == 0) ? "Editor" : "Game";
        FRenderQuality rs = disabled ? gameRS_ : FRenderQualityCVars::Read(profile);
        bool changed = false;
        changed |= ImGui::Combo("Shading",&rs.shadingModel,kShading,IM_ARRAYSIZE(kShading));
        changed |= ImGui::Checkbox("Shadows",&rs.features.shadows);
        changed |= ImGui::Checkbox("Ray Tracing",&rs.features.rayTracing);
        changed |= ImGui::Checkbox("Ray Shadows",&rs.features.rayTracedShadows);
        changed |= ImGui::Checkbox("Ray GI",&rs.features.rayTracedGI);
        changed |= ImGui::Checkbox("Ray Reflections",&rs.features.rayTracedReflections);
        changed |= ImGui::Checkbox("Ray Translucency",&rs.features.rayTracedTranslucency);

        if (ImGui::CollapsingHeader("Rasterization", ImGuiTreeNodeFlags_DefaultOpen))
        {
            int shadowSize = rs.shadowMapResolution == 512 ? 0 : rs.shadowMapResolution == 2048 ? 2 : 1;
            const char* shadowSizes[] = { "512", "1024", "2048" };
            if (ImGui::Combo("Shadow Map Resolution", &shadowSize, shadowSizes, 3)) { rs.shadowMapResolution = shadowSize == 0 ? 512 : shadowSize == 2 ? 2048 : 1024; changed = true; }
            int aaIdx = (rs.ssaa >= 2) ? 1 : 0;
            const char* aaItems[] = { "Off (1x)", "SSAA 2x" };
            if (ImGui::Combo("Anti-Aliasing", &aaIdx, aaItems, 2)) { rs.ssaa = (aaIdx == 1) ? 2 : 1; changed = true; }
            changed |= ImGui::SliderFloat("Ambient Strength", &rs.ambientStrength, 0.0f, 3.0f);
            if (editorWorld_) {
                auto& pp = editorWorld_->PostProcessSettings;
                float exposure = pp.HasExposureBiasEV() ? pp.GetExposureBiasEV() : rs.exposureEV;
                ImGui::BeginDisabled(playing_);
                const bool exposureChanged = ImGui::SliderFloat("Exposure EV", &exposure, -16.0f, 16.0f);
                if (ImGui::IsItemActivated() && !playing_) PushUndo();
                if (exposureChanged && !playing_) pp.SetExposureBiasEV(exposure);
                ImGui::EndDisabled();
                if (playing_ && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("World settings are locked during PIE");
            }
            changed |= ImGui::SliderFloat("Anisotropy", &rs.anisotropy, 1.0f, 16.0f, "%.0fx");
        }
        if (editorWorld_ && ImGui::CollapsingHeader("World Post Processing")) {
            auto& pp = editorWorld_->PostProcessSettings;
            ImGui::BeginDisabled(playing_);
            const auto slider = [&](const char* label, float& value, bool& overridden, float lo, float hi) {
                float next = value;
                const bool edited = ImGui::SliderFloat(label, &next, lo, hi);
                if (ImGui::IsItemActivated() && !playing_) PushUndo();
                if (edited && !playing_) {
                    value = std::clamp(next, lo, hi);
                    overridden = true;
                }
            };
            int method = static_cast<int>(pp.ExposureMethod);
            const char* methods[] = {"Manual", "Auto Histogram (Vulkan)"};
            if (ImGui::Combo("Exposure Method", &method, methods, 2) && !playing_) {
                PushUndo();
                pp.ExposureMethod = static_cast<EExposureMethod>(method);
                pp.bOverride_ExposureMethod = true;
            }
            if (pp.ExposureMethod == EExposureMethod::AutoHistogram) {
                slider("Min EV", pp.AutoExposureMinEV, pp.bOverride_AutoExposureMinEV,
                       -16.f, std::clamp(pp.AutoExposureMaxEV, -16.f, 24.f));
                slider("Max EV", pp.AutoExposureMaxEV, pp.bOverride_AutoExposureMaxEV,
                       std::clamp(pp.AutoExposureMinEV, -16.f, 24.f), 24.f);
                slider("Speed Up", pp.SpeedUp, pp.bOverride_SpeedUp, 0.f, 20.f);
                slider("Speed Down", pp.SpeedDown, pp.bOverride_SpeedDown, 0.f, 20.f);
            }
            slider("Bloom Intensity", pp.BloomIntensity, pp.bOverride_BloomIntensity, 0.f, 8.f);
            slider("Bloom Threshold", pp.BloomThreshold, pp.bOverride_BloomThreshold, -1.f, 16.f);
            slider("Bloom Size", pp.BloomSize, pp.bOverride_BloomSize, 0.f, 10.f);
            slider("Contrast", pp.Contrast, pp.bOverride_Contrast, 0.f, 4.f);
            slider("Saturation", pp.Saturation, pp.bOverride_Saturation, 0.f, 4.f);
            slider("Vignette Intensity", pp.VignetteIntensity, pp.bOverride_VignetteIntensity, 0.f, 1.f);
            bool fxaa = pp.bFXAA;
            if (ImGui::Checkbox("FXAA", &fxaa) && !playing_) {
                PushUndo();
                pp.bFXAA = fxaa;
                pp.bOverride_bFXAA = true;
            }
            ImGui::EndDisabled();
        }
        if (editorWorld_ && ImGui::CollapsingHeader("World Filters")) {
            auto& pp = editorWorld_->PostProcessSettings;
            auto& filters = pp.Filters;
            static const char* names[] = {"Negative", "Grayscale", "Threshold", "Posterize", "BoxBlur",
                                          "GaussianBlur", "Median", "Sharpen", "SobelEdge", "Emboss"};
            static const char* locations[] = {"BeforeTonemap", "AfterTonemap"};
            ImGui::BeginDisabled(playing_);
            ImGui::BeginDisabled(filters.size() >= 1024);
            if (ImGui::Button("Add filter")) {
                PushUndo();
                filters.push_back({EPostProcessFilter::Negative, EPostProcessLocation::AfterTonemap});
                pp.bOverride_Filters = true;
            }
            ImGui::EndDisabled();
            for (int i = 0; i < static_cast<int>(filters.size()); ++i) {
                ImGui::PushID(i);
                ImGui::Separator();
                ImGui::Text("Filter %d", i + 1);
                ImGui::SameLine();
                ImGui::BeginDisabled(i == 0);
                const bool up = ImGui::Button("Up");
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(i + 1 == static_cast<int>(filters.size()));
                const bool down = ImGui::Button("Down");
                ImGui::EndDisabled();
                ImGui::SameLine();
                const bool remove = ImGui::Button("Remove");
                if (up || down || remove) {
                    PushUndo();
                    if (remove) filters.erase(filters.begin() + i);
                    else std::swap(filters[i], filters[i + (up ? -1 : 1)]);
                    pp.bOverride_Filters = true;
                    ImGui::PopID();
                    break;
                }
                auto value = filters[i];
                int type = static_cast<int>(value.Type), location = static_cast<int>(value.Location);
                bool edit = ImGui::Combo("Type", &type, names, IM_ARRAYSIZE(names));
                if (edit) {
                    value.Type = static_cast<EPostProcessFilter>(type);
                    value.Params = value.Type == EPostProcessFilter::Threshold ? 0.5f : 6.0f;
                }
                edit |= ImGui::Combo("Location", &location, locations, IM_ARRAYSIZE(locations));
                value.Location = static_cast<EPostProcessLocation>(location);
                if (edit) PushUndo();
                const auto slider = [&](const char* label, float& v, float low, float high) {
                    const bool moved = ImGui::SliderFloat(label, &v, low, high, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                    if (ImGui::IsItemActivated()) PushUndo();
                    return moved;
                };
                edit |= slider("Weight", value.Weight, 0.f, 1.f);
                if (value.Type == EPostProcessFilter::Threshold)
                    edit |= slider("Threshold", value.Params, 0.f, location ? 1.f : 16.f);
                if (value.Type == EPostProcessFilter::GaussianBlur)
                    edit |= slider("Radius", value.Params, 0.1f, FPostProcessFilterSettings::MaxRadius);
                if (value.Type == EPostProcessFilter::Posterize) {
                    int levels = static_cast<int>(value.SafeParams());
                    if (ImGui::SliderInt("Levels", &levels, 1, 256, "%d", ImGuiSliderFlags_AlwaysClamp)) {
                        value.Params = static_cast<float>(levels);
                        edit = true;
                    }
                    if (ImGui::IsItemActivated()) PushUndo();
                }
                if (edit) { filters[i] = value; pp.bOverride_Filters = true; }
                ImGui::PopID();
            }
            ImGui::EndDisabled();
        }
        if (ImGui::CollapsingHeader("Ray Tracing", ImGuiTreeNodeFlags_DefaultOpen))
        {
            changed |= ImGui::SliderInt  ("GI Samples",        &rs.giSamples,   0, 32);
            changed |= ImGui::SliderInt  ("GI Bounces",        &rs.giBounces,   0, 4);
            changed |= ImGui::SliderFloat("GI Strength",       &rs.giStrength,  0.0f, 3.0f);
            changed |= ImGui::SliderFloat("Reflection Strength", &rs.reflStrength, 0.0f, 1.0f);
            changed |= ImGui::SliderFloat("Shininess",         &rs.shininess, 1.0f, 256.0f);
            changed |= ImGui::SliderInt  ("Shadow Samples",    &rs.shadowSamples, 1, 16);
            changed |= ImGui::SliderFloat("Shadow Softness",   &rs.shadowSoftness, 0.0f, 0.3f);
            changed |= ImGui::SliderInt  ("Temporal Frames",    &rs.temporalFrames, 1, 32);
        }

        ImGui::EndDisabled();
        ImGui::PopID();
        if (changed) { FRenderQualityCVars::Write(profile, rs); SaveRenderSettings(); }       // persist immediately to ini
    }
    ImGui::End();
}

void EditorEngine::LoadRenderSettings()
{
    // Legacy local settings are fallback; project profiles take precedence.
    FIniFile ini;
    FRenderQuality editor{};
    FRenderQuality game{};
    editor.features = proj_.defaultRenderFeatures;
    game.features = proj_.defaultRenderFeatures;
    if (ini.LoadFromFile("Config/EditorSettings.ini")) {
        editor = ReadRenderQuality(ini, "Editor", editor);
        editor = ReadRenderQuality(ini, "Render", editor);   // legacy fallback
        game = ReadRenderQuality(ini, "Game", game);
    }
    FIniFile project;
    if (project.LoadFromFile("Setting/RenderProfiles.ini")) {
        editor = ReadRenderQuality(project, "Editor", editor);
        game = ReadRenderQuality(project, "Game", game);
    }
    FRenderQualityCVars::Write("Editor", editor);
    FRenderQualityCVars::Write("Game", game);
    editorRS_ = editor;
    gameRS_ = game;
}

void EditorEngine::SaveRenderSettings()
{
    namespace fs = std::filesystem;
    std::error_code ec; fs::create_directories("Setting", ec);
    // Profiles are project settings; viewport shading remains editor-local.
    {
        std::ofstream f("Setting/RenderProfiles.ini");
        if (f) {
            f << "# Editor render preferences (auto-saved). Two profiles:\n"
                 "# [Editor] = live viewport, [Game] = packaged/PIE build.\n";
            WriteRenderQuality(f, "Editor", FRenderQualityCVars::Read("Editor"));
            WriteRenderQuality(f, "Game", FRenderQualityCVars::Read("Game"));
        }
    }
}





void EditorEngine::NewMaterial()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path folder = ResolveEditorContentFolder(contentDir_, fs::u8path(cbFolder_));
    if (folder.empty()) { cbStatus_ = "Cannot create material in this Content folder."; return; }
    std::string path;
    fs::path target;
    for (int i = 1; i < 100000; ++i) {
        target = folder / ("Material_" + std::to_string(i) + ".material");
        HANDLE file = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) { CloseHandle(file); break; }
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) { target.clear(); break; }
        target.clear();
    }
    if (target.empty()) { cbStatus_ = "Could not create a unique material file."; return; }
    if (!EditorLegacyPathFromUtf8(target.generic_u8string(), path)) {
        fs::remove(target, ec); cbStatus_ = "Cannot create material: unsupported path encoding."; return;
    }
    Material m; m.baseColor = glm::vec3(0.7f); m.roughness = 0.2425356f;
    if (!UMaterial::Save(path, m)) { fs::remove(target, ec); cbStatus_ = "Could not save the new material."; return; }
    content_.clear(); ScanContent();
    cbSelected_ = (fs::u8path(cbFolder_) / target.filename()).generic_u8string(); cbStatus_.clear();
    OpenMaterialEditor(path);
}

void EditorEngine::OpenMaterialEditor(const std::string& path)
{
    namespace fs = std::filesystem;
    const auto absolute = fs::absolute(fs::path(path)).lexically_normal().make_preferred();
    const auto current = fs::path(matEditPath_).make_preferred();
    if (!showMatEditor_ || CompareStringOrdinal(absolute.c_str(), -1, current.c_str(), -1, TRUE) != CSTR_EQUAL) {
        const auto result = UMaterial::BeginEditing(path);
        if (result == UMaterial::EBeginEditResult::ConversionTargetConflict) {
            cbStatus_ = "Could not open material for conversion: the sibling .material already exists or cannot be verified.";
            return;
        }
        if (result == UMaterial::EBeginEditResult::ReadFailed) {
            cbStatus_ = "Could not open material: the source file could not be read.";
            return;
        }
        cbStatus_.clear();
    }
    matEditPath_ = absolute.string();
    showMatEditor_ = true;
}

std::string EditorEngine::SaveMaterialAsset(const std::string& path, const Material& m)
{
    std::string target;
    const auto result = UMaterial::SaveEdited(path, m, target);
    if (result == UMaterial::EEditSaveResult::ChangedOnDisk) {
        cbStatus_ = "Could not save material: the source or conversion target changed on disk, or the conversion target already exists.";
        return path;
    }
    if (result != UMaterial::EEditSaveResult::Saved) {
        cbStatus_ = "Could not write material file.";
        return path;
    }
    cbStatus_.clear();
    content_.clear(); ScanContent();
    return target;
}

void EditorEngine::UpdateMaterialPathsAfterContentChange(const std::filesystem::path& from, const std::filesystem::path& to)
{
    namespace fs = std::filesystem;
    const fs::path root = fs::u8path(contentDir_);
    UMaterial::RemapCachedPaths(root / from, to.empty() ? fs::path() : root / to);
    if (matEditPath_.empty()) return;
    std::string path = fs::absolute(fs::path(matEditPath_)).generic_u8string();
    if (!RemapEditorContentReference(root, from, to.empty() ? from : to, path)) return;
    if (to.empty() || !EditorLegacyPathFromUtf8(path, matEditPath_)) {
        matEditPath_.clear();
        showMatEditor_ = false;
    }
}

void EditorEngine::ApplyMaterialToSelected(const std::string& path)
{
    if (playing_) return;
    auto& actors = ActiveWorld().GetScene().Actors;
    if (selected_ < 0 || selected_ >= (int)actors.size()) return;
    UMeshComponent* mc = actors[selected_]->mesh;
    if (!mc) return;
    ApplyMaterialToComponent(*mc,path);
}

void EditorEngine::ApplyMaterialToComponent(UMeshComponent& component, const std::string& path)
{
    if (playing_) return;
    if (!TryPushUndo()) return;
    component.materialRef = path;
    component.sharedMaterial = UMaterial::Resolve(path);
    component.MarkRenderStateDirty();
}

// Shared kd/ks/shininess/mirror/texture widgets (Details + Material Editor).
// Returns true if any field changed this frame.


// Project Settings: choose the DefaultWorld loaded on editor startup (and by a
// packaged game). Persisted to Setting/DefaultEngine.ini [Startup] DefaultWorld,
// preserving all unrelated settings in the existing INI file.
bool DrawEditorLuaScriptDialog(const char* popup, const std::filesystem::path& contentRoot,
    const std::filesystem::path& folder, bool subsystem, std::filesystem::path& created,
    std::string& error)
{
    static char name[256] = "NewScript.lua";
    static bool openAfter = false;
    bool done = false;
    if (ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsWindowAppearing()) {
            auto target = folder;
            if (target.empty() || *target.begin() != std::filesystem::path("Scripts")) target = "Scripts";
            std::error_code ec; std::string candidate = "NewScript.lua";
            for (int i = 1; std::filesystem::exists(contentRoot / target / candidate, ec) && !ec; ++i)
                candidate = "NewScript_" + std::to_string(i) + ".lua";
            std::snprintf(name, sizeof(name), "%s", candidate.c_str());
        }
        ImGui::TextUnformatted("Create a Lua script in Content/Scripts");
        ImGui::InputText("File name", name, sizeof(name));
        ImGui::Checkbox("Open after creation", &openAfter);
        if (!error.empty()) ImGui::TextWrapped("%s", error.c_str());
        if (ImGui::Button("Create")) {
            auto target = folder;
            if (target.empty() || *target.begin() != std::filesystem::path("Scripts")) target = "Scripts";
            if (CreateEditorLuaScript(contentRoot, target, name, subsystem, created, error)) {
                if (openAfter && !EditScriptWithShell(created, error)) error = "Script created; opening failed: " + error;
                done = true; ImGui::CloseCurrentPopup();
            } else error = "Create failed: " + error;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) { error.clear(); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    return done;
}

void EditorEngine::DrawProjectSettings()
{
    namespace fs = std::filesystem;
    static char buf[128];
    static FRenderFeatures projectFeatures;
    static bool saveFailed = false;
    static std::string worldError;
    static std::vector<std::string> scriptPaths;
    static std::string scriptStatus;
    ImGui::SetNextWindowSize(ImVec2(560, 480), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Project Settings", &showProjectSettings_))
    {
        if (ImGui::IsWindowAppearing())
        {
            saveFailed = false;
            worldError.clear();
            scriptPaths = UScriptWorldSubsystem::LoadSettings();
            scriptStatus.clear();
            FIniFile ini; std::string def;
            if (ini.LoadFromFile("Setting/DefaultEngine.ini")) def = ini.GetString("Startup", "DefaultWorld", "");
            projectFeatures = FRenderQualityCVars::Read("Game").features;
            std::snprintf(buf, sizeof(buf), "%s", def.c_str());
            refreshMovedScriptSettings_=false; movedStartupOld_.clear(); movedStartupNew_.clear();
        }
        if (refreshMovedScriptSettings_) { scriptPaths=UScriptWorldSubsystem::LoadSettings(); refreshMovedScriptSettings_=false; }
        if (!movedStartupOld_.empty()) {
            if (movedStartupOld_ == buf) std::snprintf(buf, sizeof(buf), "%s", movedStartupNew_.c_str());
            movedStartupOld_.clear(); movedStartupNew_.clear();
        }
        bool subsystemTabOpen = false;
        if (ImGui::BeginTabBar("ProjectSettingsTabs")) {
        if (ImGui::BeginTabItem("General")) {
        if (projectUseCurrentAfterSave_ && hasWorldPath_) {
            std::snprintf(buf, sizeof(buf), "%s", worldName_.c_str()); projectUseCurrentAfterSave_ = false;
        }
        ImGui::TextDisabled("DefaultWorld: loaded on editor startup (and by a packaged game).");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputText("##defworld", buf, sizeof(buf));
        if (ImGui::BeginCombo("Pick from Content", buf[0] ? buf : "(choose)"))
        {
            for (const FEditorContentAsset& e : content_)
                if (e.category == "World")
                { fs::path world = e.relativePath; world.replace_extension();
                  const std::string stem = world.generic_u8string();
                  if (ImGui::Selectable(stem.c_str())) std::snprintf(buf, sizeof(buf), "%s", stem.c_str()); }
            ImGui::EndCombo();
        }
        if (ImGui::SmallButton("Use Current World")) {
            if (hasWorldPath_) std::snprintf(buf, sizeof(buf), "%s", worldName_.c_str());
            else { projectUseCurrentAfterSave_ = true; BeginWorldPathDialog(false); }
        }
        ValidateEditorStartupWorld(contentDir_, buf, worldError);
        if (!worldError.empty()) ImGui::TextWrapped("%s", worldError.c_str());
        ImGui::Separator();
        bool hardwareRaster = true;
        ImGui::BeginDisabled(); ImGui::Checkbox("Hardware Raster (required)", &hardwareRaster); ImGui::EndDisabled();
        ImGui::Checkbox("Ray Tracing", &projectFeatures.rayTracing);
        ImGui::BeginDisabled(!projectFeatures.rayTracing);
        ImGui::Checkbox("Ray-Traced Shadows", &projectFeatures.rayTracedShadows);
        ImGui::Checkbox("Ray-Traced GI", &projectFeatures.rayTracedGI);
        ImGui::Checkbox("Ray-Traced Reflections", &projectFeatures.rayTracedReflections);
        ImGui::Checkbox("Ray-Traced Translucency", &projectFeatures.rayTracedTranslucency);
        ImGui::EndDisabled();
        ImGui::TextWrapped("Current viewport: %s", DescribeRayTracingStatus(
            ResolveRenderFeatures(activeRS().features,activeRS().shadingModel,
                playing_ ? std::optional<int>{} : std::optional<int>{EditorViewportShading()},
                ActiveWorld().GetScene().renderOverrides).features, uiStats_).c_str());
        if (!uiStats_.backendReason.empty())
            ImGui::TextWrapped("Backend note: %s", uiStats_.backendReason.c_str());
        ImGui::Separator();
        if (ImGui::Button("Save"))
        {
            saveFailed = !worldError.empty() || !FProjectDescriptor::SaveProjectSettings(
                "Setting/DefaultEngine.ini", buf, projectFeatures);
            if (!saveFailed)
            {
                proj_.defaultRenderFeatures = projectFeatures;
                FRenderQuality gameProfile=FRenderQualityCVars::Read("Game");
                gameProfile.features=projectFeatures;
                FRenderQualityCVars::Write("Game",gameProfile);
                SaveRenderSettings();
                proj_.startupWorld = buf;
                std::printf("[Editor] DefaultWorld = %s\n", buf);
            }
            else if (worldError.empty()) std::fprintf(stderr, "[Editor] Could not save Setting/DefaultEngine.ini\n");
        }
        ImGui::SameLine(); ImGui::TextDisabled("-> Setting/DefaultEngine.ini");
        if (saveFailed && worldError.empty()) ImGui::TextWrapped("Could not save project settings. Check the file and folder permissions.");
        ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Subsystems")) {
            subsystemTabOpen = true;
            if (playing_) ImGui::TextDisabled("Subsystem settings are locked during Play.");
            ImGui::BeginDisabled(playing_);
            if (!subsystemSettingsLoaded_) {
                subsystemSettingsLoaded_ = true;
                for (const auto& type : FWorldSubsystemCollection::Types()) {
                    if (!FindClassInfo(type.name, EClassKind::WorldSubsystem)) continue;
                    FSubsystemSettingsEntry entry; entry.name = type.name;
                    try {
                        entry.object.reset(type.create());
                        if (entry.object) FWorldSubsystemCollection::ApplySettings(type.name, *entry.object);
                        else entry.error = "Could not create subsystem settings.";
                        const auto pending = pendingSubsystemSettings_.find(type.name);
                        if (entry.object && pending != pendingSubsystemSettings_.end()) {
                            entry.recoveryComplete = FWorldSubsystemCollection::RestoreSettings(type.name, *entry.object, pending->second);
                            entry.dirty = true;
                            entry.error = entry.recoveryComplete ? "Unsaved settings were restored from memory; save them when the file is writable." : "Some unsaved settings no longer match this subsystem; retained in memory.";
                        }
                    } catch (const std::exception& error) { entry.error = std::string("Could not load settings: ") + error.what(); entry.object.reset(); }
                    catch (...) { entry.error = "Could not load subsystem settings."; entry.object.reset(); }
                    subsystemSettings_.push_back(std::move(entry));
                }
            }
            for (auto& entry : subsystemSettings_) {
                ImGui::PushID(entry.name.c_str());
                if (ImGui::CollapsingHeader(entry.name.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (entry.object) {
                        bool editEnded = false;
                        const bool changed = DrawReflectedDetails(entry.object.get(), entry.name, EClassKind::WorldSubsystem,
                            [](const char*) { return true; }, [] {}, [&] { editEnded = true; });
                        entry.dirty = entry.dirty || changed;
                        if (entry.dirty && editEnded) {
                            if (FWorldSubsystemCollection::SaveSettings(entry.name, *entry.object)) { entry.dirty = false; if (entry.recoveryComplete) { pendingSubsystemSettings_.erase(entry.name); entry.error.clear(); } }
                            else entry.error = "Could not save subsystem settings. Check file and folder permissions.";
                        }
                    }
                    if (!entry.error.empty()) ImGui::TextWrapped("%s", entry.error.c_str());
                }
                ImGui::PopID();
            }
            for (const auto& pending : pendingSubsystemSettings_) {
                if (std::none_of(subsystemSettings_.begin(), subsystemSettings_.end(), [&](const auto& entry) { return entry.name == pending.first; }))
                    ImGui::TextWrapped("Unsaved settings for %s are retained in memory; this subsystem is unavailable.", pending.first.c_str());
            }
            ImGui::EndDisabled();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Script Subsystems", nullptr,
                autoScriptSettings_ ? ImGuiTabItemFlags_SetSelected : 0)) {
            autoScriptSettings_ = false;
            ImGui::TextDisabled("Scripts run in order when Play or Game starts.");
            if (playing_) ImGui::TextDisabled("Script subsystem settings are locked during Play.");
            ImGui::BeginDisabled(playing_);
            auto save = [&](std::vector<std::string> next) {
                if (UScriptWorldSubsystem::SaveSettings(next, playing_, scriptStatus)) scriptPaths = std::move(next);
            };
            auto add = [&](const fs::path& full) {
                try {
                    const fs::path root = fs::absolute(fs::u8path(contentDir_)).lexically_normal();
                    const fs::path relative = full.lexically_normal().lexically_relative(root);
                    std::string normalized;
                    if (ResolveEditorContentEntryForShell(root, relative).empty() ||
                        !UScriptWorldSubsystem::NormalizeEntry(relative.generic_u8string(), normalized, scriptStatus)) {
                        if (scriptStatus.empty()) scriptStatus = "Choose a .lua file inside Content/Scripts.";
                        return;
                    }
                    if (std::find(scriptPaths.begin(), scriptPaths.end(), normalized) != scriptPaths.end()) {
                        scriptStatus = "Script is already in the list."; return;
                    }
                    auto next = scriptPaths; next.push_back(normalized); save(std::move(next));
                } catch (const std::exception& e) { scriptStatus = e.what(); }
                catch (...) { scriptStatus = "Could not add the script."; }
            };
            if (ImGui::Button("New script")) { scriptStatus.clear(); ImGui::OpenPopup("NewSubsystemScript"); }
            fs::path createdScript;
            if (DrawEditorLuaScriptDialog("NewSubsystemScript", contentDir_, fs::u8path(cbFolder_), true, createdScript, scriptStatus)) {
                const std::string launchStatus = scriptStatus;
                cbRescan_ = true; cbSelected_ = createdScript.lexically_relative(fs::absolute(fs::u8path(contentDir_))).generic_u8string();
                NavigateContentFolder(fs::u8path(cbSelected_).parent_path().generic_u8string());
                add(createdScript);
                if (!scriptStatus.empty() && scriptStatus != launchStatus) scriptStatus = "Adding subsystem failed: " + scriptStatus;
                if (!launchStatus.empty() && scriptStatus != launchStatus) scriptStatus += (scriptStatus.empty() ? "" : "\n") + launchStatus;
            }
            ImGui::Button("Add script (choose / drop)", ImVec2(-1, 0));
            if (ImGui::IsItemClicked()) ImGui::OpenPopup("PickSubsystemScript");
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(EditorLuaAssetPayload))
                    add(fs::u8path(static_cast<const char*>(payload->Data)));
                ImGui::EndDragDropTarget();
            }
            fs::path picked;
            if (ImGui::BeginPopup("PickSubsystemScript")) {
                for (size_t i = 0; i < content_.size(); ++i) {
                    const auto& asset = content_[i];
                    const auto path = SelectEditorScriptAsset(contentDir_, content_, i);
                    if (path.empty()) continue;
                    const auto label = asset.relativePath.generic_u8string();
                    if (ImGui::MenuItem(label.c_str())) picked = path;
                }
                ImGui::EndPopup();
            }
            if (!picked.empty()) add(picked);
            for (size_t i = 0; i < scriptPaths.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::TextUnformatted(scriptPaths[i].c_str());
                ImGui::SameLine();
                bool changed = false; auto next = scriptPaths;
                if (ImGui::SmallButton("Up") && i > 0) { std::swap(next[i], next[i-1]); changed = true; }
                ImGui::SameLine();
                if (ImGui::SmallButton("Down") && i+1 < next.size()) { std::swap(next[i], next[i+1]); changed = true; }
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) { next.erase(next.begin()+i); changed = true; }
                ImGui::PopID();
                if (changed) { save(std::move(next)); break; }
            }
            ImGui::EndDisabled();
            if (!scriptStatus.empty()) ImGui::TextWrapped("%s", scriptStatus.c_str());
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
        }
        if (subsystemTabWasOpen_ && !subsystemTabOpen) {
            for (auto& entry : subsystemSettings_) if (entry.dirty && entry.object) {
                if (FWorldSubsystemCollection::SaveSettings(entry.name, *entry.object)) { entry.dirty = false; if (entry.recoveryComplete) { pendingSubsystemSettings_.erase(entry.name); entry.error.clear(); } }
                else entry.error = "Could not save subsystem settings. Check file and folder permissions.";
            }
        }
        subsystemTabWasOpen_ = subsystemTabOpen;
    }
    ImGui::End();
    if (!showProjectSettings_) {
        for (auto& entry : subsystemSettings_) if (entry.dirty && entry.object) {
            if (FWorldSubsystemCollection::SaveSettings(entry.name, *entry.object)) { entry.dirty = false; if (entry.recoveryComplete) pendingSubsystemSettings_.erase(entry.name); }
            else { entry.error = "Could not save subsystem settings. Check file and folder permissions."; showProjectSettings_ = true; }
        }
        if (!showProjectSettings_) { subsystemSettings_.clear(); subsystemSettingsLoaded_ = false; subsystemTabWasOpen_ = false; }
    }
}

// Material editor window: edits the SHARED material asset (UMaterial::Resolve),
// so every object that references it updates live; Save writes the .material file.
void EditorEngine::DrawMaterialEditor()
{
    if (!showMatEditor_) return;
    ImGui::SetNextWindowSize(ImVec2(360, 320), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Material Editor", &showMatEditor_))
    {
        Material* m = matEditPath_.empty() ? nullptr : UMaterial::Resolve(matEditPath_);
        if (!m) ImGui::TextDisabled("Double-click a material in the Content Browser.");
        else
        {
            ImGui::TextDisabled("%s", matEditPath_.c_str());
            ImGui::TextColored(ImVec4(0.7f, 0.8f, 0.9f, 1), "Edits affect every object using this material.");
            ImGui::Separator();
            const bool ch = DrawMaterialFields(*m);
            ImGui::Separator();
            if (ImGui::Button("Save to .material")) matEditPath_ = SaveMaterialAsset(matEditPath_, *m);
            (void)ch; // shared renderer extracts live material values each frame
        }
    }
    ImGui::End();
}









void EditorEngine::SnapshotDetailsEditStart()
{
    // Snapshot at the same widget activation boundary as the inspector edits.
    if (ImGui::IsItemActivated()) PushUndo();
}



void EditorEngine::FinalizeShapePreview()
{
    if (!shapePreviewTarget_) return;
    shapePreviewTarget_->mesh = UMesh::Resolve(shapePreviewTarget_->meshRef);
    shapePreviewTarget_->MarkRenderStateDirty();
    shapePreviewTarget_ = nullptr;
}











void EditorEngine::CancelPendingPick()
{
    worldRenderer_.CancelQueuedPick(viewportPick_);
    viewportPick_.reset();
}

void EditorEngine::SetSelection(int index)
{
    if(index!=selected_ && landscapeDrag_) EndLandscapeDrag(false);
    CancelPendingPick();
    selected_ = index;
}

namespace {
struct FViewportPickRay {
    URay ray;
    FRenderCamera view;
    float minT = 0.f;
    float maxT = 0.f;

    bool Init(const ACamera& camera, int x, int y, int width, int height)
    {
        if (x < 0 || y < 0 || x >= width || y >= height) return false;
        const float sx = camera.l + (camera.r - camera.l) * (x + .5f) / width;
        const float sy = camera.b + (camera.t - camera.b) * (y + .5f) / height;
        ray.origin = camera.orthographic ? camera.eye + sx * camera.u + sy * camera.v : camera.eye;
        ray.direction = camera.orthographic ? -camera.w : glm::normalize(-camera.d * camera.w + sx * camera.u + sy * camera.v);
        const float depthRate = glm::dot(ray.direction, -camera.w);
        if (depthRate <= 0.f) return false;
        const float originDepth = glm::dot(ray.origin - camera.eye, -camera.w);
        minT = std::max(0.f, (camera.d - originDepth) / depthRate);
        maxT = ((camera.orthographic ? camera.farDistance : 1000.f) - originDepth) / depthRate;
        view.eye = camera.eye; view.right = camera.u; view.up = camera.v; view.backward = camera.w;
        view.left = camera.l; view.rightPlane = camera.r; view.bottom = camera.b; view.top = camera.t;
        view.nearDistance = camera.d; view.farDistance = camera.farDistance; view.orthographic = camera.orthographic;
        return minT <= maxT;
    }

    bool Intersect(const UMeshComponent& component, float limit, float& t, const bool* alpha = nullptr) const
    {
        if (!component.mesh || !component.IsVisible()) return false;
        const auto matches = [&](const Material& material) {
            return IsAlphaBlendedMaterial(material.blendMode, material.rayTracedGlass, material.opacity) == *alpha;
        };
        std::function<bool(int)> acceptsTriangle;
        if (alpha) {
            if (const Material* material = component.EffectiveOverride()) {
                if (!matches(*material)) return false;
            } else if (component.mesh->materials.empty()) {
                if (!matches(component.mesh->material)) return false;
            } else {
                const auto& slots = component.mesh->materials;
                if (std::none_of(slots.begin(), slots.end(), matches)) return false;
                acceptsTriangle = [&](int triangle) { return matches(component.mesh->materialForTri(triangle)); };
            }
        }
        int triangle;
        float u, v;
        const float end = std::min(maxT, limit);
        return minT <= end && IsRenderMeshComponentVisible(view, component) &&
            component.mesh->intersectInRange(ray, component.GetWorldMatrix(), minT, end, t, triangle, u, v, acceptsTriangle);
    }
};
}

void EditorEngine::ApplyViewportPick()
{
    if (!viewportPick_ || !viewportPick_->ready.load(std::memory_order_acquire)) return;
    const auto pick = viewportPick_;
    viewportPick_.reset();
    if (!editorWorld_ || playing_ || pick->worldId != editorWorld_->RenderHistoryId) return;
    if (!pick->ok) { PickActorAt(pickCamera_,pickX_,pickY_,pickWidth_,pickHeight_); return; }

    const auto& actors = editorWorld_->GetScene().Actors;
    int gpuIndex = -1;
    for (int i = 0; i < static_cast<int>(actors.size()); ++i)
        if (pick->owner && reinterpret_cast<std::uintptr_t>(actors[i]) == pick->owner) { gpuIndex = i; break; }

    FViewportPickRay ray;
    if (!ray.Init(pickCamera_, pickX_, pickY_, pickWidth_, pickHeight_)) { SetSelection(gpuIndex); return; }

    float best = std::numeric_limits<float>::infinity();
    if (gpuIndex >= 0) {
        // Preserve the GPU owner when its displaced surface misses the CPU ray.
        best = 0.f;
        const bool opaque = false;
        for (const auto& owned : actors[gpuIndex]->Components()) {
            if (reinterpret_cast<std::uintptr_t>(owned.get()) != pick->component) continue;
            auto* component = dynamic_cast<UMeshComponent*>(owned.get());
            float t;
            if (component && ray.Intersect(*component, ray.maxT, t, &opaque)) best = t;
            break;
        }
    }
    int chosen = gpuIndex;
    const bool alpha = true;
    for (int i = 0; i < static_cast<int>(actors.size()); ++i) {
        auto* actor = actors[i];
        if (!actor || FEditorOutliner::IsActorHidden(actor)) continue;
        for (const auto& owned : actor->Components()) {
            auto* component = dynamic_cast<UMeshComponent*>(owned.get());
            float t;
            if (component && ray.Intersect(*component, best, t, &alpha) && t < best) {
                best = t;
                chosen = i;
            }
        }
    }
    SetSelection(chosen);
}

bool EditorEngine::ProjectLandscapePoint(const ULandscapeComponent& landscape, const ACamera& camera,
                                         int point, glm::vec2 origin, glm::vec2 size, glm::vec2& screen)
{
    if(point<0 || point>=landscape.NumX*landscape.NumZ || size.x<=0 || size.y<=0) return false;
    const int x=point%landscape.NumX, z=point/landscape.NumX;
    const glm::vec4 local(x*landscape.Spacing,landscape.Heights[point]*landscape.HeightScale,z*landscape.Spacing,1.f);
    const glm::mat4 view=glm::lookAt(camera.eye,camera.eye-camera.w,camera.v);
    const glm::mat4 projection=EditorCameraProjection(camera);
    const glm::vec4 clip=projection*view*landscape.GetWorldMatrix()*local;
    if(clip.w<=0.f) return false;
    const glm::vec3 ndc=glm::vec3(clip)/clip.w;
    if(ndc.z < -1.f || ndc.z > 1.f || ndc.x < -1.f || ndc.x > 1.f || ndc.y < -1.f || ndc.y > 1.f) return false;
    screen=origin+glm::vec2((ndc.x*.5f+.5f)*size.x,(.5f-ndc.y*.5f)*size.y);
    return true;
}
int EditorEngine::PickLandscapeControlPoint(const ULandscapeComponent& landscape, const ACamera& camera,
                                             glm::vec2 origin, glm::vec2 size, glm::vec2 mouse)
{
    int result=-1; float best=9.f*9.f+1.e-3f;
    for(int point=0;point<landscape.NumX*landscape.NumZ;++point) {
        glm::vec2 screen; if(!ProjectLandscapePoint(landscape,camera,point,origin,size,screen)) continue;
        const glm::vec2 delta=mouse-screen; const float distance2=glm::dot(delta,delta);
        if(distance2>best) continue;
        const int x=point%landscape.NumX,z=point/landscape.NumX;
        const glm::vec3 local(x*landscape.Spacing,landscape.Heights[point]*landscape.HeightScale,z*landscape.Spacing);
        const glm::vec3 world(landscape.GetWorldMatrix()*glm::vec4(local,1));
        const glm::vec3 deltaWorld=world-camera.eye; const float length=glm::length(deltaWorld);
        if(length<=1.e-5f) continue;
        float t,u,v; int tri; const URay ray(camera.eye,deltaWorld/length);
        const float bias=std::max(.01f,length*.001f);
        if(landscape.intersect(ray,t,tri,u,v) && t<length-bias) continue;
        best=distance2; result=point;
    }
    return result;
}
bool EditorEngine::HandleLandscapeViewportInput(ULandscapeComponent* landscape, const ACamera& camera,
        glm::vec2 origin, glm::vec2 size, glm::vec2 mouse, bool clicked, bool down, bool escape,
        bool blocked, bool gizmoBusy, int pointHint)
{
    if(landscapeDrag_) {
        if(escape) EndLandscapeDrag(true);
        else if(down) UpdateLandscapeDrag(mouse.y);
        else EndLandscapeDrag(false);
        return true;
    }
    if(!landscape || blocked || !clicked) return false;
    const int point=pointHint==-2 ? PickLandscapeControlPoint(*landscape,camera,origin,size,mouse) : pointHint;
    if(LandscapePickPriority(gizmoBusy,point)!=1) return false;
    return BeginLandscapeDrag(landscape,point,mouse.y,camera,int(size.y));
}
bool EditorEngine::BeginLandscapeDrag(ULandscapeComponent* landscape, int point, float mouseY, const ACamera& camera, int height)
{
    if(!landscape || point<0 || point>=landscape->NumX*landscape->NumZ || height<=0) return false;
    int x=point%landscape->NumX,z=point/landscape->NumX;
    const glm::vec3 local(x*landscape->Spacing,landscape->Heights[point]*landscape->HeightScale,z*landscape->Spacing);
    const glm::vec3 world(landscape->GetWorldMatrix()*glm::vec4(local,1));
    const glm::vec3 heightAxis(landscape->GetWorldMatrix()*glm::vec4(0,landscape->HeightScale,0,0));
    const float scale=glm::length(heightAxis);
    landscape->SelectedX=x; landscape->SelectedZ=z; CancelPendingPick();
    landscapeDrag_=landscape; landscapeDragX_=x; landscapeDragZ_=z;
    landscapeDragActorIndex_=landscapeDragComponentIndex_=0; landscapeDragActorName_.clear();
    if(editorWorld_ && landscape->GetOwner()) {
        const auto& actors=editorWorld_->GetScene().Actors;
        for(size_t i=0;i<actors.size();++i) if(actors[i]==landscape->GetOwner()) {
            landscapeDragActorIndex_=i; landscapeDragActorName_=actors[i]->name;
            const auto& components=actors[i]->Components();
            for(size_t j=0;j<components.size();++j) if(components[j].get()==landscape) { landscapeDragComponentIndex_=j; break; }
            break;
        }
    }
    landscapeDragStartY_=mouseY; landscapeDragStartHeight_=landscape->Heights[point];
    const float viewHeight=camera.orthographic ? camera.orthoHeight : 2.f*glm::length(world-camera.eye)*std::tan(glm::radians(camera.fov)*.5f);
    landscapeDragUnitsPerPixel_=scale<1.e-6f ? 0.f : (heightAxis.y<0.f ? -1.f : 1.f)*viewHeight/(height*scale);
    landscapeDragUndo_=false; return true;
}
void EditorEngine::UpdateLandscapeDrag(float mouseY)
{
    if(!landscapeDrag_) return;
    float height=landscapeDragStartHeight_+(landscapeDragStartY_-mouseY)*landscapeDragUnitsPerPixel_;
    if(height==landscapeDrag_->Heights[landscapeDragZ_*landscapeDrag_->NumX+landscapeDragX_]) return;
    if(!landscapeDragUndo_) {
        std::string snapshot;
        try { snapshot=FWorldSerializer::Save(*editorWorld_); }
        catch(const std::exception& e) { throw FEditorSnapshotFailure(e.what()); }
        catch(...) { throw FEditorSnapshotFailure("unknown serialization error"); }
        auto redo=redoStack_; auto redoRevisions=redoRevisions_;
        if(undoStack_.size()>=64) {
            landscapeDragEvictedUndo_=undoStack_.front(); landscapeDragEvictedRevision_=undoRevisions_.front();
        }
        PushUndoSnapshot(std::move(snapshot));
        landscapeDragRedo_=std::move(redo); landscapeDragRedoRevisions_=std::move(redoRevisions);
        landscapeDragUndo_=true; landscapeDragUndoRevision_=undoRevisions_.back();
        if(landscapeDrag_->mesh) landscapeDrag_->mesh->SetInteractiveEditing(true);
    }
    landscapeDrag_->SetHeight(landscapeDragX_,landscapeDragZ_,height);
}
void EditorEngine::EndLandscapeDrag(bool cancel)
{
    if(!landscapeDrag_) return;
    if(cancel && landscapeDragUndo_) {
        auto entry=std::find(undoRevisions_.begin(),undoRevisions_.end(),landscapeDragUndoRevision_);
        bool laterActions=false;
        std::vector<std::pair<size_t,std::string>> staged;
        if(entry!=undoRevisions_.end()) {
            const auto index=static_cast<size_t>(entry-undoRevisions_.begin());
            laterActions=index+1<undoStack_.size();
            // Later snapshots must describe the cancelled control point too.
            try { for(size_t i=index+1;i<undoStack_.size();++i) {
                std::unique_ptr<UWorld> snapshot(FWorldSerializer::LoadForReload(undoStack_[i],true));
                if(!snapshot) throw std::runtime_error("could not prepare landscape history");
                auto& actors=snapshot->GetScene().Actors;
                if(landscapeDragActorIndex_>=actors.size()) continue;
                auto* actor=actors[landscapeDragActorIndex_];
                if(!actor || actor->name!=landscapeDragActorName_ || landscapeDragComponentIndex_>=actor->Components().size()) continue;
                auto* saved=dynamic_cast<ULandscapeComponent*>(actor->Components()[landscapeDragComponentIndex_].get());
                if(!saved || landscapeDragX_>=saved->NumX || landscapeDragZ_>=saved->NumZ) continue;
                saved->Heights[landscapeDragZ_*saved->NumX+landscapeDragX_]=landscapeDragStartHeight_;
                auto stagedScene=PrepareRenderScene(snapshot.get());
                staged.emplace_back(i,FWorldSerializer::Save(*snapshot));
            } } catch(const std::exception& e) { ReportSnapshotFailure("Cancel landscape",e.what()); return; }
              catch(...) { ReportSnapshotFailure("Cancel landscape","unknown error"); return; }
            landscapeDrag_->SetHeight(landscapeDragX_,landscapeDragZ_,landscapeDragStartHeight_);
            for(auto& item:staged) undoStack_[item.first]=std::move(item.second);
            if(laterActions) undoRevisions_[index+1]=undoRevisions_[index];
            else revision_=undoRevisions_[index];
            undoStack_.erase(undoStack_.begin()+index); undoRevisions_.erase(undoRevisions_.begin()+index);
        } else landscapeDrag_->SetHeight(landscapeDragX_,landscapeDragZ_,landscapeDragStartHeight_);
        if(laterActions) {
            landscapeDragRedo_.clear(); landscapeDragRedoRevisions_.clear();
        } else {
            redoStack_.clear(); redoRevisions_.clear();
            redoStack_.swap(landscapeDragRedo_); redoRevisions_.swap(landscapeDragRedoRevisions_);
        }
        if(landscapeDragEvictedUndo_) {
            if(!laterActions) {
                undoStack_.insert(undoStack_.begin(),*landscapeDragEvictedUndo_);
                undoRevisions_.insert(undoRevisions_.begin(),landscapeDragEvictedRevision_);
            }
            landscapeDragEvictedUndo_.reset();
        }
    } else {
        landscapeDragEvictedUndo_.reset();
        while(undoStack_.size()>64) { undoStack_.erase(undoStack_.begin()); undoRevisions_.erase(undoRevisions_.begin()); }
        landscapeDragRedo_.clear(); landscapeDragRedoRevisions_.clear();
    }
    if(landscapeDrag_->mesh) landscapeDrag_->mesh->SetInteractiveEditing(false);
    landscapeDrag_=nullptr; landscapeDragUndo_=false; landscapeDragUndoRevision_=0;
}
bool EditorEngine::BakeLandscape(ULandscapeComponent& landscape, std::string& savedPath)
{
    if(!landscape.mesh) return false;
    namespace fs=std::filesystem; std::error_code ec;
    fs::create_directories(contentDir_,ec); if(ec) return false;
    fs::path path; for(int i=1;i<100000;++i) { path=fs::path(contentDir_)/("Landscape_"+std::to_string(i)+".mesh"); if(!fs::exists(path,ec)) break; if(ec) return false; }
    if(ec || fs::exists(path,ec) || !landscape.mesh->SaveBinary(path.string().c_str())) return false;
    savedPath=path.string(); content_.clear(); ScanContent(); return true;
}

ACamera EditorEngine::PrepareViewportCamera(UWorld& world, int w, int h)
{
    ACamera cam = world.GetCamera();
    if (!playing_) {
        cam.eye = camEye_;
        cam.SetOrientation(camYaw_, camPitch_);
        cam.orthographic = false;
        cam.SetFOV(60.0f, float(w) / float(h));
        world.GetCamera() = cam;
        if (viewportProjection_ != 0) {
            cam.orthographic=true;
            cam.orthoHeight=orthoHeight_;
            if (viewportProjection_==1) { cam.u={1,0,0}; cam.v={0,0,-1}; cam.w={0,1,0}; }
            else if (viewportProjection_==2) { cam.u={1,0,0}; cam.v={0,1,0}; cam.w={0,0,1}; }
            else { cam.u={0,0,-1}; cam.v={0,1,0}; cam.w={1,0,0}; }
            const int axis = viewportProjection_ == 1 ? 1 : viewportProjection_ == 2 ? 2 : 0;
            std::unordered_map<const UMesh*, float> meshReach;
            float minDepth=0.f, maxDepth=0.f;
            for (const auto* actor : world.GetScene().Actors) if (actor && !FEditorOutliner::IsActorHidden(actor)) {
                for (const auto& component : actor->Components()) {
                    const auto* meshComponent = dynamic_cast<const UMeshComponent*>(component.get());
                    if (!meshComponent || !meshComponent->IsVisible() || !meshComponent->mesh) continue;
                    const UMesh& mesh = *meshComponent->mesh;
                    glm::vec3 localMin, localMax;
                    if (!mesh.LocalBounds(localMin, localMax)) continue;
                    float reach;
                    if (const auto* material = meshComponent->EffectiveOverride()) reach = RenderMaterialDisplacementReach(*material);
                    else {
                        auto [cached, inserted] = meshReach.try_emplace(&mesh, 0.f);
                        if (inserted) {
                            if (mesh.materials.empty()) cached->second = RenderMaterialDisplacementReach(mesh.material);
                            else for (const auto& material : mesh.materials)
                                cached->second = std::max(cached->second, RenderMaterialDisplacementReach(material));
                        }
                        reach = cached->second;
                    }
                    glm::vec3 lo, hi;
                    GetRenderMeshWorldBounds(localMin, localMax, meshComponent->GetWorldMatrix(), reach, lo, hi);
                    if (std::isfinite(lo[axis])) minDepth = std::min(minDepth, lo[axis] - orthoCenter_[axis]);
                    if (std::isfinite(hi[axis])) maxDepth = std::max(maxDepth, hi[axis] - orthoCenter_[axis]);
                }
                const float depth = actor->GetActorLocation()[axis] - orthoCenter_[axis];
                if (std::isfinite(depth)) { minDepth=std::min(minDepth,depth); maxDepth=std::max(maxDepth,depth); }
            }
            const float margin=std::max(10.f,orthoHeight_);
            const float eyeDistance=maxDepth+margin;
            cam.eye=orthoCenter_+cam.w*eyeDistance;
            cam.d=std::max(.01f,margin*.1f);
            cam.farDistance=std::max(eyeDistance-minDepth+margin,cam.d+1.f);
            cam.SetFOV(60.0f, float(w) / float(h));
        }
    } else {
        cam.orthographic=false;
        cam.SetFOV(60.0f, float(w) / float(h));
        world.GetCamera()=cam;
    }
    return cam;
}

void EditorEngine::RenderViewport(FSceneRenderer& renderer)
{
    if (developerOverride_.ActiveOverride()!=ELegacyRendererOverride::None && viewportPick_) {
        renderer.CancelQueuedPick(viewportPick_);
        if (editorWorld_ && !playing_ && viewportPick_->worldId==editorWorld_->RenderHistoryId)
            PickActorAt(pickCamera_,pickX_,pickY_,pickWidth_,pickHeight_);
        viewportPick_.reset();
    }
    ApplyViewportPick();
    if (viewportWidth_ <= 0 || viewportHeight_ <= 0) { viewportShown_ = false; return; }
    const int w = viewportWidth_, h = viewportHeight_;
    // Apply the editor fly-camera to the active world's camera for this render.
    UWorld& world = ActiveWorld();
    ACamera cam = PrepareViewportCamera(world, w, h);

    if (viewportTarget_.Kind() != ERenderTargetKind::TextureViewport ||
        !viewportTarget_.Resize(w, h, ContextGeneration()))
        viewportTarget_ = FRenderTarget::TextureViewport(*worldRenderer_.Device(), w, h, ContextGeneration());

    FRenderQuality frameQuality = activeRS();
    frameQuality.depthView = depthView_;
    const auto resolved = ResolveRenderFeatures(frameQuality.features, frameQuality.shadingModel,
        playing_ ? std::optional<int>{} : std::optional<int>{EditorViewportShading()}, world.GetScene().renderOverrides);
    FRenderFeatures requestFeatures = resolved.features;
    const FBackendSelection& backend =
        RayTracingBackendSelection();
    const FDeveloperRenderFrame developerFrame{&world, &cam, &viewportTarget_,
        &requestFeatures, &frameQuality, &backend, ContextGeneration(), resolved.shadingModel};
    FSceneViewOptions viewOptions;
    viewOptions.showGrid = showViewportGrid_;
    if (!playing_) for (AActor* actor : world.GetScene().Actors)
        if (FEditorOutliner::IsActorHidden(actor)) viewOptions.hiddenActors.insert(actor);
    if (ImGui::GetCurrentContext() && ImGui::GetCurrentContext()->WithinFrameScope) ++viewportCallsInsideUI_;
    else ++viewportCallsOutsideUI_;
    viewportShown_ = developerOverride_.Render(developerFrame, [&] { return renderer.Render(
        world, cam, viewportTarget_, requestFeatures,
        frameQuality, backend, ContextGeneration(), playing_ ? nullptr : &viewOptions, resolved.shadingModel,
        playing_ ? WidgetApp().TakeDrawList() : nullptr); });
    if (developerSettings_.legacyOverride != developerOverride_.ActiveOverride())
    {
        developerSettings_.legacyOverride = developerOverride_.ActiveOverride();
        developerSettings_.Save();
    }
    renderedCamera_ = cam;
    renderedWorld_ = &world;
}

void EditorEngine::DrawViewport()
{
    viewportFocused_ = ImGui::IsWindowFocused();
    viewportAcceptsPointer_ = false;
    viewportImageValid_ = false;
    const auto resolvedViewport = ResolveRenderFeatures(activeRS().features, activeRS().shadingModel,
        playing_ ? std::optional<int>{} : std::optional<int>{EditorViewportShading()}, ActiveWorld().GetScene().renderOverrides);
    const FRenderFeatures viewportFeatures = resolvedViewport.features;

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const int w = (int)avail.x, h = (int)avail.y;
    if (w <= 0 || h <= 0) { viewportWidth_ = viewportHeight_ = 0; flying_ = false; return; }

    viewportWidth_ = w; viewportHeight_ = h;
    UWorld& world = ActiveWorld();
    const ACamera& cam = renderedCamera_;
    const bool shown = viewportShown_ && renderedWorld_ == &world;
    if (shown && viewportTarget_.ColorResource() && !viewportTarget_.UITextureHandle()) {
        ImGui::Dummy(avail); flying_ = false; return;
    }
    if (shown && viewportTarget_.ColorResource()) {
        const auto uv=worldRenderer_.Device()->UITextureUV();
        ImGui::Image(static_cast<ImTextureID>(viewportTarget_.UITextureHandle()), avail, ImVec2(uv.u0,uv.v0), ImVec2(uv.u1,uv.v1));
    }
    else { flying_ = false; return; }
    const ImVec2 imageMin = ImGui::GetItemRectMin();
    viewportImageX_ = imageMin.x; viewportImageY_ = imageMin.y;
    if (playing_) WidgetApp().SetViewportRect({imageMin.x, imageMin.y}, {(float)w, (float)h});
    const bool imageHovered = ImGui::IsItemHovered();
    viewportImageWindow_ = ImGui::GetCurrentWindow();
    viewportImageValid_ = true;

    // Content Browser -> viewport drops: a mesh spawns a new actor; a material is
    // applied to the actor under the cursor (ray-picked at the drop point).
    if (!playing_ && ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_MESH")) {
            std::string path; if (EditorLegacyPathFromUtf8((const char*)pl->Data, path)) ImportAsset(path);
        }
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_MAT"))
        { std::string path; UMeshComponent* hit=nullptr; if (EditorLegacyPathFromUtf8((const char*)pl->Data, path) && PickActor(w, h, true, &hit) && hit) ApplyMaterialToComponent(*hit,path); }
        ImGui::EndDragDropTarget();
    }

    if (!playing_) DrawViewportOverlays(cam, imageMin.x, imageMin.y, w, h);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float fps = ImGui::GetIO().Framerate;
    char fpsText[64]; std::snprintf(fpsText, sizeof(fpsText), u8"%.0f FPS  \u00b7  %.2f ms", fps, fps > 0.f ? 1000.f / fps : 0.f);
    const std::string rtText = DescribeRayTracingStatus(viewportFeatures, uiStats_);
    const float statsW = std::min((float)w, std::max(ImGui::CalcTextSize(fpsText).x, ImGui::CalcTextSize(rtText.c_str()).x) + 16.f);
    const ImVec2 statsMin(imageMin.x + w - statsW - 8.f, imageMin.y + 42.f), statsMax(imageMin.x + w - 8.f, imageMin.y + 78.f);
    viewportStatsMin_ = showViewportStats_ ? glm::vec2(statsMin.x, statsMin.y) : glm::vec2(0.f);
    viewportStatsMax_ = showViewportStats_ ? glm::vec2(statsMax.x, statsMax.y) : glm::vec2(0.f);
    const bool hideOverlays = playing_ && WidgetApp().HasVisibleWidgets();
    if (!hideOverlays) {
    if (showViewportStats_) {
        draw->AddRectFilled(statsMin, statsMax, IM_COL32(0,0,0,89), 4.f);
        draw->AddText(ImVec2(statsMin.x + 8, statsMin.y + 3), IM_COL32(160,220,170,255), fpsText);
        draw->AddText(ImVec2(statsMin.x + 8, statsMin.y + 19), IM_COL32(160,160,160,255), rtText.c_str());
    }
    }
    const char* help = cam.orthographic ? u8"RMB Pan   \u00b7   Scroll Zoom   \u00b7   F Focus" : u8"RMB + WASD/QE Fly   \u00b7   Ctrl+C/V Copy/Paste   \u00b7   Del Delete";
    const ImVec2 helpSize = ImGui::CalcTextSize(help);
    const ImVec2 helpMin(imageMin.x + std::max(0.f, (float)w - helpSize.x - 8.f), imageMin.y + h - helpSize.y - 5.f);
    if (!playing_) draw->AddText(helpMin, IM_COL32(122,122,122,255), help);

    bool barHovered=false;
    const bool popupWasOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    if (!hideOverlays) {
    ImGui::SetCursorScreenPos(ImVec2(imageMin.x + 6.f, imageMin.y + 6.f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(20/255.f,20/255.f,20/255.f,.82f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1,1,1,.06f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 4.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(3,1));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6,3));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4,0));
    const float barW = std::max(1.f, (float)w - 12.f);
    ImGui::BeginChild("##ViewportBar", ImVec2(barW, 26.f), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (ImGui::Button(u8"\ue115")) ImGui::OpenPopup("ViewportMenu");
    if (ImGui::BeginPopup("ViewportMenu")) {
        DrawDeveloperLifecycleBadges(DescribeDeveloperSettings(developerSettings_, viewportFeatures, uiStats_.activeRayBackend));
        if (const auto* legacy = LegacyFeature(developerOverride_.ActiveOverride())) ImGui::TextDisabled("%s", legacy->displayName.c_str());
        ImGui::TextWrapped("RT status: %s", uiStats_.backendReason.empty() ? "Awaiting first rendered frame" : uiStats_.backendReason.c_str());
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    const char* projectionNames[] = {"Perspective", "Top", "Front", "Side"};
    const std::string projectionLabel = std::string(u8"\ue1a5 ") + projectionNames[viewportProjection_] + u8" \ue06d";
    if (ImGui::Button(projectionLabel.c_str())) ImGui::OpenPopup("ViewportProjection");
    if (ImGui::BeginPopup("ViewportProjection")) {
        for (int mode=0; mode<4; ++mode) if (ImGui::MenuItem(projectionNames[mode], nullptr, viewportProjection_==mode)) {
            if (viewportProjection_==0 && mode!=0) orthoCenter_=camEye_-renderedCamera_.w*10.f;
            viewportProjection_=mode;
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    const int shading = resolvedViewport.shadingModel;
    ImGui::Text(u8"\ue178 Lit \u00b7 %s", kShading[shading]);
    ImGui::SameLine(); ImGui::Checkbox("Depth View", &depthView_);
    ImGui::SameLine(); if (ImGui::Button(u8"\ue0ba Show \ue06d")) ImGui::OpenPopup("ViewportShow");
    if (ImGui::BeginPopup("ViewportShow")) {
        ImGui::MenuItem("Colliders", nullptr, &showViewportColliders_);
        ImGui::MenuItem("Light icons", nullptr, &showViewportLights_);
        const bool gridAvailable = developerOverride_.ActiveOverride() == ELegacyRendererOverride::None;
        if (ImGui::MenuItem("Grid", nullptr, gridAvailable && showViewportGrid_, gridAvailable))
            showViewportGrid_ = !showViewportGrid_;
        if (!gridAvailable) ImGui::SetItemTooltip("The viewport grid requires the hardware renderer.");
        ImGui::EndPopup();
    }
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), barW-120.f));
    if (ImGui::Button("Snap")) ImGui::OpenPopup("SnapSettings");
    if (ImGui::BeginPopup("SnapSettings")) {
        bool changed=false;
        changed |= ImGui::MenuItem("Translation",nullptr,&translationSnap_);
        if (ImGui::BeginMenu("Translation increment")) { for (float value : { .1f,.5f,1.f,5.f,10.f }) { char label[32]; std::snprintf(label,sizeof(label),"%g",value); if (ImGui::MenuItem(label,nullptr,translationSnapStep_==value)) { translationSnapStep_=value; changed=true; } } ImGui::EndMenu(); }
        changed |= ImGui::MenuItem("Rotation",nullptr,&rotationSnap_);
        if (ImGui::BeginMenu("Rotation increment")) { for (float value : { 5.f,10.f,15.f,30.f,45.f,90.f }) { char label[32]; std::snprintf(label,sizeof(label),"%g degrees",value); if (ImGui::MenuItem(label,nullptr,rotationSnapStep_==value)) { rotationSnapStep_=value; changed=true; } } ImGui::EndMenu(); }
        changed |= ImGui::MenuItem("Scale",nullptr,&scaleSnap_);
        if (ImGui::BeginMenu("Scale increment")) { for (float value : { .01f,.05f,.1f,.25f,.5f,1.f }) { char label[32]; std::snprintf(label,sizeof(label),"%g",value); if (ImGui::MenuItem(label,nullptr,scaleSnapStep_==value)) { scaleSnapStep_=value; changed=true; } } ImGui::EndMenu(); }
        if (changed) SaveSnapSettings();
        ImGui::EndPopup();
    }
    ImGui::SameLine(); if (ImGui::Button(viewportMaximized_ ? u8"\ue11a" : u8"\ue112")) viewportMaximized_ = !viewportMaximized_;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(viewportMaximized_ ? "Restore viewport" : "Maximize viewport");
    barHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
    ImGui::EndChild();
    ImGui::PopStyleVar(4); ImGui::PopStyleColor(2);
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const auto inside = [&](ImVec2 lo, ImVec2 hi) { return mouse.x >= lo.x && mouse.x < hi.x && mouse.y >= lo.y && mouse.y < hi.y; };
    const bool popupOpen = popupWasOpen || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    const bool overlayBlocked = barHovered || (!hideOverlays && showViewportStats_ && inside(statsMin, statsMax)) ||
        (!playing_ && inside(helpMin, ImVec2(helpMin.x + helpSize.x, helpMin.y + helpSize.y))) || popupOpen;
    viewportAcceptsPointer_ = imageHovered && !overlayBlocked;
    if (popupOpen) flying_ = false;

    if (shown)
    {
        // ---- transform gizmo (ImGuizmo) over the selected actor, editor only ----
        // ImGuizmo needs standard GL matrices, but the engine renders with the FCG
        // convention; we build a matching glm lookAt/perspective (same eye/fwd/up/
        // fov/aspect) purely to drive the gizmo overlay -- it lines up with the
        // rendered image in screen space. Edits decompose back into actor TRS.
        bool gizmoBusy = false;
        auto& actors = world.GetScene().Actors;
        ULandscapeComponent* selectedLandscape=nullptr;
        if(!playing_ && selected_>=0 && selected_<int(actors.size()) && !FEditorOutliner::IsActorHidden(actors[selected_]))
            selectedLandscape=dynamic_cast<ULandscapeComponent*>(actors[selected_]->mesh);
        const bool pointClick=!overlayBlocked && imageHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        const int pointUnderMouse=pointClick && selectedLandscape ? PickLandscapeControlPoint(*selectedLandscape,cam,
            {imageMin.x,imageMin.y},{float(w),float(h)},{mouse.x,mouse.y}) : -1;
        if (!playing_ && selected_ >= 0 && selected_ < (int)actors.size() && !FEditorOutliner::IsActorHidden(actors[selected_]))
        {
            ImGuizmo::SetOrthographic(cam.orthographic);
            ImGuizmo::AllowAxisFlip(false);   // keep axes fixed (no camera-facing flip)
            ImGuizmo::SetDrawlist();
            const ImVec2 rmin = imageMin;
            ImGuizmo::SetRect(rmin.x, rmin.y, (float)w, (float)h);

            const glm::mat4 view = glm::lookAt(cam.eye, cam.eye - cam.w, cam.v);
            // Build the projection from the camera's actual frustum planes (l/r/b/t
            // at near distance d) -- matches the rendered image exactly and avoids
            // any radians/degrees ambiguity in glm::perspective.
            const glm::mat4 proj = EditorCameraProjection(cam);
            if (stressAutoGizmo_ && stressDone_ == 1 && stressGizmoStep_ == 0) {
                const glm::vec3 origin = actors[selected_]->GetActorLocation();
                const glm::vec4 a = proj * view * glm::vec4(origin, 1.f);
                const glm::vec4 b = proj * view * glm::vec4(origin + glm::vec3(1.f, 0.f, 0.f), 1.f);
                if (a.w > 0.f && b.w > 0.f) {
                    const glm::vec2 center(imageMin.x + (a.x / a.w + 1.f) * .5f * w, imageMin.y + (1.f - a.y / a.w) * .5f * h);
                    const glm::vec2 endpoint(imageMin.x + (b.x / b.w + 1.f) * .5f * w, imageMin.y + (1.f - b.y / b.w) * .5f * h);
                    const glm::vec2 delta = endpoint - center;
                    if (glm::length(delta) > .01f) {
                        const glm::vec2 direction = glm::normalize(delta);
                        stressGizmoStartX_ = center.x + direction.x * 25.f; stressGizmoStartY_ = center.y + direction.y * 25.f;
                        stressGizmoEndX_ = center.x + direction.x * 80.f; stressGizmoEndY_ = center.y + direction.y * 80.f;
                    }
                }
            }
            const ImGuizmo::OPERATION op = gizmoOp_ == 1 ? ImGuizmo::ROTATE
                                         : gizmoOp_ == 2 ? ImGuizmo::SCALE
                                                         : ImGuizmo::TRANSLATE;
            const ImGuizmo::MODE mode = gizmoLocal_ ? ImGuizmo::LOCAL : ImGuizmo::WORLD;

            AActor* a = actors[selected_];
            glm::mat4 model = a->RootComponent->GetWorldMatrix();
            const float translation[3] = { translationSnapStep_, translationSnapStep_, translationSnapStep_ };
            const float rotation[3] = { rotationSnapStep_, rotationSnapStep_, rotationSnapStep_ };
            const float scale[3] = { scaleSnapStep_, scaleSnapStep_, scaleSnapStep_ };
            const float* snap = gizmoOp_ == 0 && translationSnap_ ? translation : gizmoOp_ == 1 && rotationSnap_ ? rotation : gizmoOp_ == 2 && scaleSnap_ ? scale : nullptr;
            ImGuizmo::Enable(!landscapeDrag_ && pointUnderMouse<0 && (!overlayBlocked || (!popupOpen && ImGuizmo::IsUsing())));
            const bool changed = ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(proj),
                                                      op, mode, glm::value_ptr(model), nullptr, snap);
            ImGuizmo::Enable(true);

            // Snapshot once at drag start: Manipulate only edits the local `model`
            // here -- the actor's TRS is still the pre-edit state until SetActor*
            // below -- so PushUndo() now captures the correct "before" world.
            const bool usingNow = ImGuizmo::IsUsing();
            if (usingNow && !gizmoWasUsing_) PushUndo();
            gizmoWasUsing_ = usingNow;

            if (changed)
            {
                if (stressRequireInteractions_ && stressDone_ == 1 && !stressSawGizmo_) {
                    stressSawGizmo_ = true; std::puts("[GameModule] stress observed gizmo drag");
                }
                // The gizmo edits the WORLD matrix; convert back to the parent's
                // local space so a parented actor's relative TRS stays correct.
                glm::mat4 local = model;
                if (a->RootComponent->attachParent)
                    local = glm::inverse(a->RootComponent->attachParent->GetWorldMatrix()) * model;
                glm::vec3 t, r, s;
                ImGuizmo::DecomposeMatrixToComponents(glm::value_ptr(local), &t.x, &r.x, &s.x);
                a->RootComponent->SetRelativeTransform(t, r, s);
            }
            gizmoBusy = ImGuizmo::IsOver() || ImGuizmo::IsUsing();
        }

        // Markers have priority over the gizmo at their screen-space radius.
        if(selectedLandscape) {
            draw->PushClipRect(imageMin,ImVec2(imageMin.x+w,imageMin.y+h),true);
            for(int point=0;point<selectedLandscape->NumX*selectedLandscape->NumZ;++point) {
                glm::vec2 screen; if(!ProjectLandscapePoint(*selectedLandscape,cam,point,{imageMin.x,imageMin.y},{float(w),float(h)},screen)) continue;
                bool chosen=point==selectedLandscape->SelectedZ*selectedLandscape->NumX+selectedLandscape->SelectedX;
                draw->AddCircleFilled(ImVec2(screen.x,screen.y),chosen?5.f:3.5f,chosen?IM_COL32(255,176,32,255):IM_COL32(225,235,245,230));
                draw->AddCircle(ImVec2(screen.x,screen.y),chosen?5.f:3.5f,IM_COL32(25,30,35,255));
            }
            draw->PopClipRect();
        }
        const bool controlConsumed=HandleLandscapeViewportInput(selectedLandscape,cam,{imageMin.x,imageMin.y},
            {float(w),float(h)},{mouse.x,mouse.y},pointClick,ImGui::IsMouseDown(ImGuiMouseButton_Left),
            ImGui::IsKeyPressed(ImGuiKey_Escape,false),overlayBlocked,gizmoBusy,pointUnderMouse);

        // Green collision wireframes over the viewport (box edges + sphere rings).
        if (showViewportColliders_ || !playing_) DrawColliders(cam, imageMin.x, imageMin.y, w, h);

        // Latch fly-mode while RMB is held (so hover flicker during a drag does
        // not interrupt simultaneous rotate + WASD movement).
        if (!overlayBlocked && imageHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            flying_ = true;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Right))
            flying_ = false;

        if (flying_ && !playing_)
            UpdateEditorCamera(w, h);
        else if (!playing_ && !overlayBlocked && !gizmoBusy && !controlConsumed && imageHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            const auto mouse=ImGui::GetIO().MousePos;
            const float fx=(mouse.x-imageMin.x)/avail.x, fy=(mouse.y-imageMin.y)/avail.y;
            if ((resolvedViewport.shadingModel==2 || resolvedViewport.shadingModel==3) && !depthView_ &&
                developerOverride_.ActiveOverride()==ELegacyRendererOverride::None) {
                auto pick=std::make_shared<FViewportPickRequest>();
                pick->x=fx; pick->y=fy; pick->worldId=world.RenderHistoryId;
                pickCamera_=cam; pickWidth_=w; pickHeight_=h;
                pickX_=static_cast<int>(fx*w); pickY_=h-1-static_cast<int>(fy*h);
                CancelPendingPick(); viewportPick_=pick; worldRenderer_.QueuePick(std::move(pick));
            } else { worldRenderer_.CancelQueuedPick(viewportPick_); viewportPick_.reset(); PickActor(w,h); }
        }

        // Mouse wheel over the viewport: dolly the camera along its forward axis
        // (zoom in/out). Shift = faster. -w is forward (ACamera convention).
        if (!playing_ && !overlayBlocked && imageHovered && !flying_)
        {
            const float wheel = ImGui::GetIO().MouseWheel;
            if (wheel != 0.0f)
            {
                if (cam.orthographic) orthoHeight_=std::clamp(orthoHeight_*std::exp(-wheel*.12f),.1f,1000.f);
                else { const float step = (ImGui::GetIO().KeyShift ? 4.0f : 1.2f) * wheel; camEye_ += (-cam.w) * step; }
            }
        }
    }
}

void EditorEngine::UpdateEditorCamera(int /*w*/, int h)
{
    ImGuiIO& io = ImGui::GetIO();

    if (viewportProjection_ != 0) {
        orthoCenter_ += (-renderedCamera_.u*io.MouseDelta.x + renderedCamera_.v*io.MouseDelta.y) * (orthoHeight_/std::max(h,1));
        return;
    }

    // RMB drag -> yaw/pitch (yaw matches cursor direction).
    camYaw_   += io.MouseDelta.x * 0.15f;
    camPitch_ -= io.MouseDelta.y * 0.15f;
    camPitch_  = (camPitch_ >  89.0f) ?  89.0f : (camPitch_ < -89.0f ? -89.0f : camPitch_);

    // WASD/QE fly along the current basis -- applied together with rotation.
    ACamera& cam = editorWorld_->GetCamera();
    cam.SetOrientation(camYaw_, camPitch_);
    const glm::vec3 fwd = -cam.w, right = cam.u, up = cam.v;
    const float speed = (io.KeyShift ? 14.0f : 5.0f) * io.DeltaTime;
    if (ImGui::IsKeyDown(ImGuiKey_W)) camEye_ += fwd   * speed;
    if (ImGui::IsKeyDown(ImGuiKey_S)) camEye_ -= fwd   * speed;
    if (ImGui::IsKeyDown(ImGuiKey_D)) camEye_ += right * speed;
    if (ImGui::IsKeyDown(ImGuiKey_A)) camEye_ -= right * speed;
    if (ImGui::IsKeyDown(ImGuiKey_E)) camEye_ += up    * speed;
    if (ImGui::IsKeyDown(ImGuiKey_Q)) camEye_ -= up    * speed;
}

bool EditorEngine::PickActor(int w, int h, bool preserveOnMiss, UMeshComponent** hitMesh)
{
    const ImVec2 mn(viewportImageX_, viewportImageY_);
    const ImVec2 mp = ImGui::GetIO().MousePos;
    const float fx = (mp.x - mn.x) / (float)w;          // 0..1 left->right
    const float fy = (mp.y - mn.y) / (float)h;          // 0..1 top->bottom
    const int px = (int)(fx * w);
    const int py = h - 1 - (int)(fy * h);               // FBO/ray origin = bottom-left

    return PickActorAt(renderedCamera_,px,py,w,h,preserveOnMiss,hitMesh);
}

bool EditorEngine::PickActorAt(const ACamera& cam, int px, int py, int w, int h, bool preserveOnMiss, UMeshComponent** hitMesh)
{
    if (hitMesh) *hitMesh=nullptr;
    FViewportPickRay ray;
    if (!ray.Init(cam, px, py, w, h)) {
        if (!preserveOnMiss) SetSelection(-1); else CancelPendingPick();
        return false;
    }
    auto& actors = ActiveWorld().GetScene().Actors;
    float best = std::numeric_limits<float>::infinity();
    int bestIdx = -1;
    UMeshComponent* bestMesh = nullptr;
    for (int i = 0; i < (int)actors.size(); ++i)
    {
        auto* actor = actors[i];
        if (!actor || (!playing_ && FEditorOutliner::IsActorHidden(actor))) continue;
        for (const auto& owned : actor->Components()) {
            auto* component = dynamic_cast<UMeshComponent*>(owned.get());
            float t;
            if (component && ray.Intersect(*component, best, t) && t < best) {
                best = t;
                bestIdx = i;
                bestMesh = component;
            }
        }
    }
    if (bestIdx >= 0 || !preserveOnMiss) SetSelection(bestIdx);
    else CancelPendingPick();
    if (hitMesh) *hitMesh=bestMesh;
    return bestIdx >= 0;
}

void EditorEngine::DrawViewportOverlays(const ACamera& cam, float imgX, float imgY, int w, int h)
{
    const glm::mat4 view = glm::lookAt(cam.eye, cam.eye - cam.w, cam.v);
    const glm::mat4 proj = EditorCameraProjection(cam);
    const glm::mat4 vp = proj * view;
    auto project = [&](const glm::vec3& p, ImVec2& out) {
        const glm::vec4 c = vp * glm::vec4(p, 1.f);
        if (c.w <= 1e-4f) return false;
        const glm::vec3 n = glm::vec3(c) / c.w;
        out = ImVec2(imgX + (n.x * .5f + .5f) * w, imgY + (1.f - (n.y * .5f + .5f)) * h);
        return true;
    };
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(ImVec2(imgX, imgY), ImVec2(imgX+w, imgY+h), true);
    if (showViewportLights_) {
        for (AActor* actor : ActiveWorld().GetScene().Actors) {
            const auto* light = dynamic_cast<const ALight*>(actor);
            if (!light || !light->lightComp || (!playing_ && FEditorOutliner::IsActorHidden(actor))) continue;
            ImVec2 at;
            if (!project(light->lightComp->GetWorldLocation(),at) || at.x<imgX || at.y<imgY || at.x>imgX+w || at.y>imgY+h) continue;
            draw->AddCircle(at, 13.f, IM_COL32(242,193,78,180), 20, 1.f);
            draw->AddText(ImVec2(at.x-7.f,at.y-7.f), IM_COL32(242,210,122,255), u8"\ue1c2");
            const ImVec2 size = ImGui::CalcTextSize(actor->name.c_str());
            const ImVec2 label(at.x-size.x*.5f,at.y+16.f);
            draw->AddRectFilled(ImVec2(label.x-3.f,label.y-1.f), ImVec2(label.x+size.x+3.f,label.y+size.y+1.f), IM_COL32(0,0,0,160), 3.f);
            draw->AddText(label, IM_COL32(230,230,230,255), actor->name.c_str());
        }
    }
    draw->PopClipRect();
}

void EditorEngine::DrawColliders(const ACamera& cam, float imgX, float imgY, int w, int h)
{
    // Only the SELECTED actor's collider, and only while its Collision component
    // is the one selected in Details (Unreal-style: collision shown on select).
    auto& actors = ActiveWorld().GetScene().Actors;
    if (selected_ < 0 || selected_ >= (int)actors.size()) return;
    if (!playing_ && FEditorOutliner::IsActorHidden(actors[selected_])) return;
    auto* volume = playing_ ? nullptr : dynamic_cast<APostProcessVolume*>(actors[selected_]);
    UShapeComponent* sel = showViewportColliders_ && detailComp_ == DetailCollision ? actors[selected_]->physics : nullptr;
    if (!sel && !volume) return;

    const glm::mat4 view = glm::lookAt(cam.eye, cam.eye - cam.w, cam.v);
    const glm::mat4 proj = EditorCameraProjection(cam);
    const glm::mat4 vp   = proj * view;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = IM_COL32(60, 230, 90, 255);            // Unreal-ish collision green

    auto project = [&](const glm::vec3& p, ImVec2& out) -> bool
    {
        glm::vec4 c = vp * glm::vec4(p, 1.0f);
        if (c.w <= 1e-4f) return false;                      // behind camera
        glm::vec3 ndc = glm::vec3(c) / c.w;
        out = ImVec2(imgX + (ndc.x * 0.5f + 0.5f) * w,
                     imgY + (1.0f - (ndc.y * 0.5f + 0.5f)) * h);
        return true;
    };
    auto line = [&](const glm::vec3& a3, const glm::vec3& b3)
    {
        ImVec2 pa, pb;
        if (project(a3, pa) && project(b3, pb)) dl->AddLine(pa, pb, col, 1.5f);
    };

    if (volume) {
        const auto& transform = volume->RootComponent->GetWorldMatrix();
        const glm::vec3 he = volume->HalfExtents; glm::vec3 v[8];
        for (int i = 0; i < 8; ++i) v[i] = glm::vec3(transform * glm::vec4(glm::vec3((i & 1) ? he.x : -he.x, (i & 2) ? he.y : -he.y, (i & 4) ? he.z : -he.z), 1.f));
        const int edges[12][2] = {{0,1},{1,3},{3,2},{2,0},{4,5},{5,7},{7,6},{6,4},{0,4},{1,5},{2,6},{3,7}};
        for (auto& edge : edges) line(v[edge[0]], v[edge[1]]);
    }
    if (sel) {
    UShapeComponent* p = sel;
        const glm::mat4& transform = p->GetWorldMatrix();

        if (p->GetShape() == EShape::Box)
        {
            const glm::vec3 he = static_cast<UBoxComponent*>(p)->halfExtents;
            glm::vec3 v[8];
            for (int i = 0; i < 8; ++i)
                v[i] = glm::vec3(transform * glm::vec4(glm::vec3((i & 1) ? he.x : -he.x,
                                     (i & 2) ? he.y : -he.y,
                                     (i & 4) ? he.z : -he.z), 1.f));
            const int edges[12][2] = {{0,1},{1,3},{3,2},{2,0}, {4,5},{5,7},{7,6},{6,4},
                                      {0,4},{1,5},{2,6},{3,7}};
            for (auto& e : edges) line(v[e[0]], v[e[1]]);
        }
        else if (p->GetShape() == EShape::Sphere)
        {
            const float r = static_cast<USphereComponent*>(p)->radius;
            const int N = 28;
            for (int ring = 0; ring < 3; ++ring)
                for (int i = 0; i < N; ++i)
                {
                    const float t0 = (float)i / N * 6.2831853f;
                    const float t1 = (float)(i + 1) / N * 6.2831853f;
                    glm::vec3 p0, p1;
                    if (ring == 0) { p0 = {std::cos(t0), std::sin(t0), 0}; p1 = {std::cos(t1), std::sin(t1), 0}; }
                    else if (ring == 1) { p0 = {std::cos(t0), 0, std::sin(t0)}; p1 = {std::cos(t1), 0, std::sin(t1)}; }
                    else { p0 = {0, std::cos(t0), std::sin(t0)}; p1 = {0, std::cos(t1), std::sin(t1)}; }
                    line(glm::vec3(transform * glm::vec4(p0 * r, 1.f)), glm::vec3(transform * glm::vec4(p1 * r, 1.f)));
                }
        }
    }
}

void EditorEngine::FocusActor(int idx)
{
    auto& actors = ActiveWorld().GetScene().Actors;
    if (idx < 0 || idx >= (int)actors.size()) return;
    AActor* a = actors[idx];
    SetSelection(idx);

    glm::vec3 target = a->GetActorLocation();
    float dist = 6.0f;
    glm::vec3 mn(1e30f), mx(-1e30f); bool hasBounds=false;
    for (const auto& component:a->Components()) if (const auto* mesh=dynamic_cast<const UMeshComponent*>(component.get()); mesh && mesh->IsVisible() && mesh->mesh) {
        auto snapshot=MakeRenderMeshSnapshot(*mesh); if (!snapshot.hasBounds) continue;
        snapshot.modelTransform=mesh->GetWorldMatrix(); glm::vec3 lo,hi; GetRenderMeshWorldBounds(snapshot,lo,hi);
        mn=glm::min(mn,lo); mx=glm::max(mx,hi); hasBounds=true;
    }
    if (hasBounds) {
        target = (mn+mx)*.5f;
        const glm::vec3 ext = mx-mn;
        dist = glm::max(4.0f, glm::max(ext.x, glm::max(ext.y, ext.z)) * 1.6f);
    }

    if (viewportProjection_ != 0) { orthoCenter_=target; orthoHeight_=std::clamp(dist*2.f,.1f,1000.f); return; }
    // Forward from the current yaw/pitch (matches ACamera::SetOrientation).
    const float cy = std::cos(glm::radians(camYaw_)),  sy = std::sin(glm::radians(camYaw_));
    const float cp = std::cos(glm::radians(camPitch_)), sp = std::sin(glm::radians(camPitch_));
    const glm::vec3 fwd(sy * cp, sp, -cy * cp);
    camEye_ = target - fwd * dist;                                       // look at the actor
}

#endif // GAME_BUILD
