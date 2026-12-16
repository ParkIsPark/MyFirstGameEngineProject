#pragma once
#include "Engine.h"
#include "FUIApplication.h"
#include "UWorld.h"
#include "ACamera.h"
#include "FRenderQuality.h"
#include "FSceneRenderer.h"
#include "FViewportClient.h"
#include "BuildManager.h"
#include "../Framework/FDllWatcher.h"
#include "../Framework/FGameModuleHost.h"
#include "FEditorAssetWorkflow.h"
#include "FFileDialog.h"
#include "UMesh.h"
#include "../Developer/FDeveloperWorldRenderRoute.h"
#include "../Script/FLuaProperties.h"

#include <vector>
#include <string>
#include <memory>
#include <filesystem>
#include <optional>
#include <unordered_map>

inline std::string MakePlayWindowArguments(const std::string& world, bool vulkan, bool demoHUD) {
    return "--game \"" + world + "\" --rhi=" + (vulkan ? "vulkan" : "gl") + (demoHUD ? " --demo-hud" : "");
}
inline std::filesystem::path MakePlaySnapshotPath(const std::filesystem::path& contentRoot,
    unsigned long process, unsigned long long serial) {
    try { std::error_code ec; const auto root=std::filesystem::absolute(contentRoot,ec);
        if (ec) return {};
        return root.parent_path() / "Saved" / "PlaySessions" /
            ("session-" + std::to_string(process) + "-" + std::to_string(serial) + ".world");
    } catch (...) { return {}; }
}

struct FPlayTarget { bool buildFirst = false; std::string sln, project, gameExe; std::filesystem::path solutionPath; };
struct FEditorSelectionMemo { std::vector<std::string> selectedNames, hiddenNames; std::vector<int> hiddenIndices; std::string detailsTarget; int selectedIndex = -1, detailsIndex = -1; bool detailsLocked = false; };

class UMesh;
class AActor;
class ALight;
struct FPostProcessVolumeProperties;
struct ImGuiWindow;

// ---------------------------------------------------------------------------
// EditorEngine (page 7) — an Engine variant that overlays a Dear ImGui editor
// (Unreal-style: Toolbar / World Outliner / Details / Viewport) over a live
// UWorld. Reuses the base Engine's window + GL context + main loop.
//
//   Stage 1  ImGui shell + panel layout
//   Stage 2  Viewport renders the scene into an FBO -> ImGui::Image
//   Stage 3  Outliner/Details bound to a real UWorld; editing reflects live
// ---------------------------------------------------------------------------
class ULandscapeComponent;
class EditorEngine : public Engine
{
public:
    static FPlayTarget ResolvePlayTarget(const std::filesystem::path& editorExe, bool singleExecutableGame = false);
    void SetSingleExecutableGame(bool enabled) { singleExecutableGame_ = enabled; }
    EditorEngine();
    ~EditorEngine() override;
    void ConfigureGameModule(FGameModuleHost& host);
    FWorldRendererStats RendererStats() const { return worldRenderer_.Stats(); }
    std::uint64_t ViewportCallsOutsideUI() const { return viewportCallsOutsideUI_; }
    std::uint64_t ViewportCallsInsideUI() const { return viewportCallsInsideUI_; }

protected:
    void OnStartup() override;
    void OnShutdown() override;
    void Render()    override;
    void TickEditorObjects(float dt) override;
    void ProcessRequestedLevel() override;
    void BeforeFrame() override;
    void RunPendingFileDialog(const FFileDialog::Queue::Picker& picker);
    bool OnWindowCloseRequested() override;
    UWorld* TickWorld() override { return playing_ ? pieWorld_ : nullptr; }
    UWorld* EndOfFrameUpdateWorld() override { return playing_ ? pieWorld_ : editorWorld_; }
    IUIFrame* UIFrame() override { return nullptr; }
    void FilterWorldInput(FInputState& input) override;
    void FilterWidgetInput(FInputSnapshot& input) override;

private:
    friend class FGameModuleHost;
    friend class FEditorViewportClient;
    friend struct FEditorDeletionTestAccess;
    friend class FEditorToolbar; friend class FEditorMenuBar; friend class FEditorBottomTabs;
    friend class FEditorStatusBar; friend class FEditorOutliner; friend class FEditorContentBrowser; friend class FEditorDetailsPanel;
    bool SaveWorld();                    // editor world -> Content/<name>.world
    enum class EWorldRequest { None, New, Open, Quit };
    void RequestWorldAction(EWorldRequest request, const std::filesystem::path& path = {});
    bool CanReplaceWorld() const { return !playing_ && !reloadDeferred_ && !pendingPlayBuild_; }
    void ExecuteWorldAction();
    void DrawUnsavedWorldPrompt();
    void BeginWorldPathDialog(bool creating);
    void DrawWorldPathDialog();
    bool WriteWorldTo(const std::filesystem::path& stem);
    bool worldPathDialog_ = false, worldPathNew_ = false, worldPathOverwrite_ = false, savePendingAction_ = false;
    bool hasWorldPath_ = false, projectUseCurrentAfterSave_ = false;
    std::string worldPathError_, worldPromptError_;
    char worldPathFolder_[512] = {}, worldPathLeaf_[256] = {};
    EWorldRequest pendingWorldRequest_ = EWorldRequest::None;
    std::filesystem::path pendingWorldPath_;
    bool NewWorld(std::unique_ptr<UWorld> world, const std::string& name);
    void NewMaterial();                  // write a fresh Content/Material_N.material
    void OpenMaterialEditor(const std::string& path);
    void ApplyMaterialToSelected(const std::string& path);  // assign a material asset to the selection
    // Save a material to a native .material (a .mtl source is written as <stem>.material,
    // never overwritten). Refreshes the browser; returns the path actually written.
    std::string SaveMaterialAsset(const std::string& path, const Material& m);
    void UpdateMaterialPathsAfterContentChange(const std::filesystem::path& from, const std::filesystem::path& to);
    void LoadWorld(const std::filesystem::path& path);   // replace editor world from a .world
    void SetEditorWorld(UWorld* w, const std::string& name, bool restoreUndo = false, std::unique_ptr<FStagedRenderScene> staged = {});  // swap + rebind UI state
    void FinalizeShapePreview();

    // Undo/redo via whole-world snapshots (FWorldSerializer text). PushUndo()
    // captures the CURRENT state before a mutation; Undo/Redo swap states.
    void PushUndo();
    void PushUndoSnapshot(std::string snapshot);
    bool TryPushUndo() noexcept;
    void ReportSnapshotFailure(const char* operation, const char* detail) noexcept;
    void Undo();
    void Redo();
    void ClearHistory();
    AActor* AddActor(const char* type, const std::string& name, bool gameFactory = false);
    AActor* AddGameActor(const std::string& type);
    void CopySelected();                  // Ctrl+C -> clone selected into clipboard
    void PasteClipboard();                // Ctrl+V -> spawn a clone of the clipboard
    void DuplicateSelected();
    void DeleteSelected();                // Delete -> remove the selected actor
    void DeleteActorAt(int index);        // shared editor deletion; preserves child world TRS
    void ImportAsset(const std::filesystem::path& path);  // .obj/.fbx -> mesh actor; .world -> load
    bool ReplaceMeshFromAsset(UMeshComponent& component, const std::filesystem::path& path);
    bool ImportContentAsset(const std::filesystem::path& path, const std::filesystem::path& destination,
        std::filesystem::path& relative);
    void RebuildActorNames();            // resync actorNames_ from scene actors
    void SetDemoHUD(bool enabled);
    bool demoHUDEnabled_ = false;
    std::shared_ptr<UWidget> demoHUDRoot_;
    void BeginPIE();
    void PollGameModule();
    bool CanReloadNow() const;
    void RunReloadTestHooks();
    void RunStressTestTick();
    void RunM5StressTick();
    void OnPlay();                       // Editor -> PIE: deep-copy + BeginPlay (in-window)
    void OnStop();                       // PIE -> Editor
    void LaunchGameProcess();            // save world -> spawn argv0 --game (new window)
    bool BuildProject(bool standalone);
    bool BuildEngine();
    // Lossless deep copy (name + transform + mesh[shared] + material + physics +
    // lights + camera + shadingModel). resetPhysics zeroes velocity (for PIE).
protected:
    std::unique_ptr<UWorld> CopyWorldViaText(const UWorld& src);
    UWorld* CopyWorld(UWorld& src, bool resetPhysics = false, bool undoSnapshot = false);
    AActor* CloneActor(AActor* src, bool resetPhysics = false);  // deep copy one actor
private:
    FEditorSelectionMemo RememberSelection() const;
    void RestoreSelection(const FEditorSelectionMemo& memo);
    UWorld& ActiveWorld() { return (playing_ && pieWorld_) ? *pieWorld_ : *editorWorld_; }
    void DrawUI();
    void DrawMenuBar();
    void DrawToolbar();
    void DrawOutliner();
    void DrawDetails();
    AActor* DetailsActor();
    void DrawActorTransformDetails(AActor& actor);
    void DrawMeshDetails(UMeshComponent& mc);
    void DrawCollisionDetails(UShapeComponent& phys);
    void DrawPostProcessVolumeDetails(FPostProcessVolumeProperties& volume);
    void DrawLightDetails(ALight& light);
    void DrawScriptDetails(AActor& actor, UScriptComponent& script);
    bool SetScriptOverride(UScriptComponent& script, const std::string& name, FLuaPropertyValue value, std::uint32_t gesture = 0);
    bool RemoveScriptOverride(UScriptComponent& script, const std::string& name);
    void DrawAddComponentDetails(AActor& actor);
    bool AttachGameComponent(AActor& actor, const std::string& typeName);
    bool RemoveEditorComponent(AActor& actor, UActorComponent* component);
    void SnapshotDetailsEditStart();
    void DrawViewport();
    void RenderViewport(FSceneRenderer& renderer);
    ACamera PrepareViewportCamera(UWorld& world, int width, int height);
    void DrawContentBrowser();
    void NavigateContentFolder(const std::string& folder);
    void DuplicateContentAsset(const std::string& relative);
    void QueueContentMove(const std::filesystem::path& from, const std::filesystem::path& to);
    bool ApplyContentMove(const std::filesystem::path& from, const std::filesystem::path& to);
    std::vector<std::string> FindContentReferences(const std::filesystem::path& path);
    std::filesystem::path pendingContentFrom_, pendingContentTo_, referenceDeletePath_;
    std::vector<std::string> pendingContentReferences_, deleteContentReferences_;
    bool refreshMovedScriptSettings_ = false;
    std::string movedStartupOld_, movedStartupNew_;
    void DrawBuildLog();                  // background-build output panel
    void DrawOutputLog();
    void DrawKeyboardShortcuts();
    void LoadRecentWorlds();
    void SaveRecentWorlds();
    void RememberRecentWorld(const std::string& name);
    void DrawWorldPicker();
    void DrawNewCppClassDialog();
    bool newCppClassRequested_ = false;
    std::vector<std::string> recentWorlds_;
    bool worldPickerRequested_ = false;
    bool showOutputLog_ = false;
    bool showOutliner_ = true, showDetails_ = true, showContentBrowser_ = true, showViewport_ = true;
    bool showKeyboardShortcuts_ = false, showViewportStats_ = true;
    std::string observedEditorStatus_;
    std::string loggedEditorStatus_;
    double statusToastUntil_ = 0;
    void DrawProjectSettings();           // set the DefaultWorld (Setting/DefaultEngine.ini)
    void DrawMaterialEditor();            // double-click a .material -> edit the shared asset
    bool DrawMaterialFields(Material& m, UMeshComponent* componentTarget = nullptr); // shared material widgets
    void DrawRenderSettings();            // AA / GI quality popup (persisted to ini)
    void LoadRenderSettings();            // project render profiles -> members
    void SaveRenderSettings();            // profiles -> Setting/RenderProfiles.ini
    void DrawStatusBar(float x, float y, float w, float h);
    void ScanContent();
    // Copy an imported asset (mesh/texture and its sidecars) into Content/ so the
    // project still finds it on the next launch. Returns the in-Content path (or
    // the original path if it is already inside Content/ or cannot be copied).
    std::string CopyToContent(const std::string& src);
    // Re-parent an actor in the scene graph (outliner drag-drop). Keeps the child's
    // world transform when representable; parent==nullptr detaches. Rejects cycles and shear.
    void SetActorParent(AActor* child, AActor* parent);
    void UpdateEditorCamera(int w, int h);   // RMB-fly + WASD (when viewport active)
    bool PickActor(int w, int h, bool preserveOnMiss = false, UMeshComponent** hitMesh = nullptr);
    bool PickActorAt(const ACamera& camera, int px, int py, int w, int h, bool preserveOnMiss = false, UMeshComponent** hitMesh = nullptr);
    void ApplyMaterialToComponent(UMeshComponent& component, const std::string& path);
    void SetSelection(int index);
    void CancelPendingPick();
    void ApplyViewportPick();
    static bool ProjectLandscapePoint(const ULandscapeComponent& landscape, const ACamera& camera,
                                      int point, glm::vec2 origin, glm::vec2 size, glm::vec2& screen);
    static int PickLandscapeControlPoint(const ULandscapeComponent& landscape, const ACamera& camera,
                                         glm::vec2 origin, glm::vec2 size, glm::vec2 mouse);
    static int LandscapePickPriority(bool gizmoBusy, int point) { return point >= 0 ? 1 : (gizmoBusy ? 0 : 2); }
    bool HandleLandscapeViewportInput(ULandscapeComponent* landscape, const ACamera& camera,
                                      glm::vec2 origin, glm::vec2 size, glm::vec2 mouse,
                                      bool clicked, bool down, bool escape, bool blocked, bool gizmoBusy, int pointHint = -2);
    bool BeginLandscapeDrag(ULandscapeComponent* landscape, int point, float mouseY, const ACamera& camera, int height);
    void UpdateLandscapeDrag(float mouseY);
    void EndLandscapeDrag(bool cancel);
    bool BakeLandscape(ULandscapeComponent& landscape, std::string& savedPath);

    void FocusActor(int idx);                // frame the editor camera on an actor
    // Draw green collision-shape wireframes over the viewport (Unreal-style).
    void DrawColliders(const ACamera& cam, float imgX, float imgY, int w, int h);
    void DrawViewportOverlays(const ACamera& cam, float imgX, float imgY, int w, int h);

    // OS file drag-drop -> ImportAsset (routes through the window user-pointer).
    static void dropTrampoline(struct GLFWwindow* win, int count, const char** paths);
    void HandleFileDrop(int count, const char** paths);

    FUIApplication uiFrame_;
    FFileDialog::Queue fileDialogs_;
    bool imguiReady_   = false;
    bool resetLayout_ = false;
    bool comparisonMode_ = false;
    float comparisonDockLeftWidth_ = 0.f;
    unsigned long long revision_ = 0, savedRevision_ = 0, nextRevision_ = 1;
    std::vector<unsigned long long> undoRevisions_, redoRevisions_;
    bool showDemo_     = false;
    bool showBuildLog_ = true;
    bool showRenderSettings_ = false;
    bool showDeveloperSettings_ = false;
    FDeveloperSettings developerSettings_;
    FDeveloperOverrideController developerOverride_{CreateDeveloperWorldRenderRoute};
    bool showMatEditor_ = false;          // material editor window open
    std::string matEditPath_;             // Content path of the material being edited
    bool showProjectSettings_ = false;    // Project Settings window open
    struct FSubsystemSettingsEntry { std::string name, error; std::unique_ptr<UWorldSubsystem> object; bool dirty = false, recoveryComplete = true; };
    std::vector<FSubsystemSettingsEntry> subsystemSettings_;
    std::unordered_map<std::string, FWorldSubsystemSettingsSnapshot> pendingSubsystemSettings_;
    bool subsystemSettingsLoaded_ = false;
    bool subsystemTabWasOpen_ = false;
    FPlayTarget menuPlayTarget_;
    bool fileMenuOpen_ = false;
    bool recentMenuOpen_ = false;
    FPlayTarget buildMenuTarget_;
    bool buildMenuOpen_ = false;
    bool autoScriptSettings_ = false;
    // Render settings (ini-persisted): independent Editor + Game profiles. The
    // editor viewport uses editorRS_, the played game (PIE + standalone) uses
    // gameRS_, so the editing view and the game can render differently.
    FRenderQuality editorRS_;
    FRenderQuality gameRS_;
    int            rsTab_ = 0;    // Render Settings window: 0 = Editor, 1 = Game
    FRenderQuality& activeRS() { return playing_ ? gameRS_ : editorRS_; }
    FWorldRendererStats uiStats_{};
    BuildManager buildMgr_;
    struct FOutputLogEntry { size_t entry; int firstRow; };
    std::shared_ptr<const BuildManager::LogEntries> outputLogSnapshot_;
    std::vector<FOutputLogEntry> outputLogEntries_;
    int outputLogRowCount_ = 0;
    unsigned outputLogFilters_ = 0;
    bool pendingPlayLaunch_ = false;
    bool singleExecutableGame_ = false;
    bool pendingPlayBuild_ = false;
    bool reloadDeferred_ = false, reloadSafePoint_ = false;
    FGameModuleHost* gameModule_ = nullptr;
    FDllWatcher dllWatcher_;
    uint64_t observedDllStamp_ = 0, engineDllStamp_ = 0, engineImportStamp_ = 0;
    uint64_t inactiveRejectedHash_ = 0;
    std::string moduleStatus_;
    void ReportModuleFailure(const std::string& message);
    uintmax_t observedDllSize_ = 0;
    std::filesystem::path runningEngineDir_;
    void RecordReloadAttempt(uint64_t stamp, uintmax_t size) { observedDllStamp_ = stamp; observedDllSize_ = size; }
    bool HasObservedDll(uint64_t stamp, uintmax_t size) const { return stamp == observedDllStamp_ && size == observedDllSize_; }
    void UpdateGizmoLatch(bool targetExists, bool mouseDown) { if (!targetExists || !mouseDown) gizmoWasUsing_ = false; }
    bool engineRestartReported_ = false;
    bool autoPlay_ = false, autoPlayTriggered_ = false;
    int autoPlayFrames_ = 120, autoPlayingFrames_ = 0;
    std::string stressA_, stressB_, stressActorName_;
    int stressCycles_ = 0, stressDone_ = 0, stressPhase_ = 0, stressFrames_ = 0;
    bool stressRequireInteractions_ = false, stressSawGizmo_ = false, stressSawDrop_ = false, stressInteractionPrompted_ = false;
    bool stressAutoDrop_ = false;
    bool stressM5_ = false, stressAutoGizmo_ = false;
    int stressGizmoStep_ = 0;
    float stressGizmoStartX_ = -1.f, stressGizmoStartY_ = -1.f, stressGizmoEndX_ = -1.f, stressGizmoEndY_ = -1.f;
    std::string stressCapturePrefix_;
    std::shared_ptr<FScreenshotResult> stressScreenshot_;
    std::vector<std::uint64_t> stressPrivateBytes_, stressHandleCounts_;
    glm::vec3 stressInitialLocation_{};
    int stressDropStep_ = 0;
    float stressSourceX_ = -1.f, stressSourceY_ = -1.f, stressTargetX_ = -1.f, stressTargetY_ = -1.f;
    size_t stressComponents_ = 0;
    uint64_t stressExpectedStamp_ = 0;
    bool reloadTestPending_ = false;
    int reloadTestFrames_ = 0;
    std::string retryBad_, retryValid_;
    int retryPhase_ = 0, retryFrames_ = 0;
    bool retryRestoreFixture_ = false;
    bool retrySourceChangeFixture_ = false;
    uint64_t retryAttempts_ = 0, retryExpectedStamp_ = 0;
    UWorld* retryWorld_ = nullptr;
    void RunRetryTestTick();
    bool autoPieOpenTest_ = false, autoPieOpenAwait_ = false;
    std::string testMissingDll_, testInvalidDll_, testThrowDll_;
    std::string testThrowStartupDll_, testThrowRegistrationDll_;
    bool testRollbackFailure_ = false;
    struct FGridDrag { ULandscapeComponent* owner = nullptr; int x = 0, z = 0; std::vector<float> heights; } gridDrag_;
    std::string pendingPlayExe_, pendingPlayArgs_;
    std::filesystem::path pendingPlaySnapshot_;
    bool depthView_  = false;    // CPU raster preview: grayscale depth instead of shade
    int viewportProjection_ = 0; // 0 perspective, 1 top, 2 front, 3 side
    glm::vec3 orthoCenter_ = glm::vec3(0.f);
    float orthoHeight_ = 20.f;
    bool viewportMaximized_ = false;
    bool showViewportGrid_ = true, showViewportLights_ = true, showViewportColliders_ = true;
    bool translationSnap_ = false, rotationSnap_ = false;
    bool scaleSnap_ = false;
    float translationSnapStep_ = .5f, rotationSnapStep_ = 15.f, scaleSnapStep_ = .1f;
    void LoadSnapSettings();
    void SaveSnapSettings();
    float viewportImageX_ = 0.f, viewportImageY_ = 0.f;
    int  gizmoOp_    = 0;        // ImGuizmo op: 0=Translate 1=Rotate 2=Scale
    bool gizmoLocal_ = false;    // gizmo space: false=World, true=Local
    bool playing_    = false;    // Editor vs PIE (Stage 5)
    int  selected_   = -1;       // index into editorWorld_ actors
    std::unique_ptr<UMesh> shapePreview_;
    UMeshComponent* shapePreviewTarget_ = nullptr;
    static constexpr int DetailActor = 0;
    static constexpr int DetailMesh = 1;
    static constexpr int DetailCollision = 2;
    static constexpr int DetailLight = 3;
    static constexpr int DetailScriptBase = 4;
    bool detailsLocked_ = false;
    AActor* detailsLockedActor_ = nullptr;
    AActor* detailsNameActor_ = nullptr;
    AActor* detailsDisplayedActor_ = nullptr;
    UActorComponent* detailSelectedComponent_ = nullptr;
    char detailsNameBuffer_[256] = {};
    bool detailsNameEditing_ = false;
    int detailComp_ = DetailActor; // built-in kind, or DetailScriptBase + Components() index
    std::string worldName_ = "Untitled";   // Content-relative stem -> Content/<worldName_>.world

    std::vector<std::string> undoStack_, redoStack_;
    ULandscapeComponent* landscapeDrag_ = nullptr;
    int landscapeDragX_ = 0, landscapeDragZ_ = 0;
    std::size_t landscapeDragActorIndex_=0, landscapeDragComponentIndex_=0;
    std::string landscapeDragActorName_;
    float landscapeDragStartY_ = 0.f, landscapeDragStartHeight_ = 0.f, landscapeDragUnitsPerPixel_ = 0.f;
    bool landscapeDragUndo_ = false;
    unsigned long long landscapeDragUndoRevision_ = 0;
    std::optional<std::string> landscapeDragEvictedUndo_;
    unsigned long long landscapeDragEvictedRevision_ = 0;
    std::vector<std::string> landscapeDragRedo_;
    std::vector<unsigned long long> landscapeDragRedoRevisions_;
    bool gizmoWasUsing_ = false;              // latch: snapshot once per gizmo drag

    UWorld*   editorWorld_ = nullptr;   // the live edited world (replaceable: New/Load)
    UWorld*   pieWorld_    = nullptr;    // spawned on Play (deep copy of editorWorld_)
    std::string clipboard_;             // serialized detached actor for Ctrl+C/Ctrl+V
    FSceneRenderer worldRenderer_;
    FEditorViewportClient viewportClient_{*this};
    int viewportWidth_ = 0, viewportHeight_ = 0;
    bool viewportShown_ = false;
    std::uint64_t viewportCallsOutsideUI_ = 0, viewportCallsInsideUI_ = 0;
    ACamera renderedCamera_;
    UWorld* renderedWorld_ = nullptr;
    FRenderTarget viewportTarget_;
    std::shared_ptr<FViewportPickRequest> viewportPick_;
    ACamera pickCamera_;
    int pickX_ = 0, pickY_ = 0, pickWidth_ = 0, pickHeight_ = 0;

    std::vector<std::string> actorNames_;   // parallel to scene.Actors

    std::vector<std::filesystem::path> contentFolders_;
    std::vector<FEditorContentAsset> content_; // recursive scan, paths relative to Content/
    std::string contentDir_ = "Content";    // dir ScanContent actually read from
    int  cbFilter_ = 0;                     // 0=All, then category tabs in DrawContentBrowser
    char cbSearch_[256] = {};
    std::string cbFolder_, cbSelected_, cbRenamePath_, cbStatus_, cbPendingDelete_, cbWatchDir_;
    std::string cbClipboard_;
    bool cbClipboardCut_ = false;
    AActor* actorRenameActor_ = nullptr;
    bool actorRenameFocus_ = false;
    std::vector<std::string> cbBack_, cbForward_;
    void* cbWatch_ = nullptr;
    double cbDirtyAt_ = -1;
    bool cbRescan_ = false, cbRenameFocus_ = false, contentBrowserVisible_ = false;
    char cbBuf_[512] = {};                   // rename / import-path text buffer
    std::string scriptValidation_;           // most recent Script Details validation
    std::uint32_t scriptGestureId_ = 0; UScriptComponent* scriptGestureScript_ = nullptr; std::uint64_t scriptGestureRevision_ = 0;
    UMeshComponent* activeMaterialUndoTarget_ = nullptr; // stable key during one ImGui drag
    bool materialUndoCaptured_ = false;

    // editor fly-camera state (applied to editorWorld_'s camera each frame)
    glm::vec3 camEye_   = glm::vec3(0.0f, 0.0f, 0.0f);
    float     camYaw_   = 0.0f;   // degrees; 0 looks into -Z
    float     camPitch_ = 0.0f;
    bool      flying_   = false;  // RMB held since pressed over the viewport
    bool      viewportFocused_ = false;
    bool      pieEscapeStops_ = false;
    bool      viewportAcceptsPointer_ = false;
    bool      viewportImageValid_ = false;
    ImGuiWindow* viewportImageWindow_ = nullptr;
    glm::vec2 viewportStatsMin_{}, viewportStatsMax_{};
};
