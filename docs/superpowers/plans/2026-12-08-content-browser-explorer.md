# Content Browser Explorer Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make the editor Content Browser behave like a file explorer over the real `Content/` folder tree (direct-children grid with folder tiles, clickable breadcrumb with back/forward/up, folder create/rename, recycle-bin delete, drag-to-move, automatic refresh, Show in Explorer).

**Architecture:** Filesystem mutations live in `FEditorAssetWorkflow` (ImGui/GL-free, reuses the existing safe-path and reparse helpers). The panel moves out of `FEditorPanels.cpp` into `Engine/Editor/UI/FEditorContentBrowser.cpp`, which owns view state, the change-notification watcher and the Windows Shell calls (recycle bin, Explorer). `content_` stays a recursive file list; the per-folder view is a draw-time filter.

**Tech Stack:** C++17, VS2022 Win32, Dear ImGui (docking), Win32 `FindFirstChangeNotificationW`, `SHFileOperationW`, `ShellExecuteW`.

**Spec:** `docs/superpowers/specs/2026-12-08-content-browser-explorer-design.md`

## Global Constraints

- Win32 only; build `Engine.sln` `Debug|Win32` with `$env:_CL_='/FS'` and `/m:1 /nr:false`.
- New `.h/.cpp` files registered in all six files: `Engine.vcxproj(.filters)`, `Test/Test.vcxproj(.filters)`, `Template/Template.vcxproj(.filters)`.
- `FEditorAssetWorkflow.cpp` must still compile under the g++ `TASK7_UCRT_FILESYSTEM_ONLY` recipe: no Shell32/ImGui calls in it.
- Keep payload names `ASSET_MESH`/`ASSET_MAT`/`ASSET_TEX`/`ASSET_LUA` and their payload format (resolved full path, generic UTF-8, NUL-terminated), double-click actions, `codePageSupported` dimming, glyph literals.
- `content_` remains the recursive list used by the world menu, material picker and script picker.
- Rescan only at the start of `DrawContentBrowser` on the game thread.
- No reference fix-up after move/rename (documented limitation).
- Do not touch rendering, Details panel material code, or anything outside the files listed below (a parallel PBR effort edits `FEditorPanels.cpp` Details code).

## Review Focus

1. Moving a folder into itself or its descendant must be rejected without touching disk (test in Task 1).
2. Rename/move onto an existing name must fail with an error, never overwrite (test in Task 1).
3. Delete of the Content root or a path escaping Content (`..`, reparse point) must be rejected (test in Task 1).
4. After an external delete of the currently open folder, the browser must fall back to the nearest existing parent instead of showing an empty/invalid path (Task 2, verified in the capture step).
5. Auto refresh must not fire while a rename box is active and must not run in the middle of another panel's `content_` loop (Task 2, by construction: rescan at top of `DrawContentBrowser`, deferred while renaming).

---

### Task 1: Folder-aware filesystem operations

**Files:**
- Modify: `Engine/Editor/FEditorAssetWorkflow.h`, `Engine/Editor/FEditorAssetWorkflow.cpp`
- Test: `Test/ScriptEditorWorkflowTest.cpp` (inside the `TASK7_UCRT_FILESYSTEM_ONLY`-compatible section, next to the existing rename/delete checks around line 195-215)

**Interfaces (Produces):**
```cpp
// All paths relative to contentRoot; empty relative path = Content root.
// Return the safe absolute path of an existing directory under Content, or empty.
std::filesystem::path ResolveEditorContentFolder(
    const std::filesystem::path& contentRoot, const std::filesystem::path& relativeFolder);
// Create parent/<leaf>; if leaf is empty use "NewFolder", "NewFolder1", ... first free.
// On success outRelative = created folder relative path.
bool CreateEditorContentFolder(const std::filesystem::path& contentRoot,
    const std::filesystem::path& parentRelative, const std::filesystem::path& leaf,
    std::filesystem::path& outRelative, std::string& error);
// Rename a file OR folder (non-root) to a sibling leaf; never overwrites.
bool RenameEditorContentEntry(const std::filesystem::path& contentRoot,
    const std::filesystem::path& relativeEntry, const std::filesystem::path& newLeaf,
    std::string& error);
// Move a file OR folder (non-root) into destFolderRelative; never overwrites;
// rejects moving a folder into itself/descendant and no-op moves into its current parent.
bool MoveEditorContentEntry(const std::filesystem::path& contentRoot,
    const std::filesystem::path& relativeEntry, const std::filesystem::path& destFolderRelative,
    std::filesystem::path& outRelative, std::string& error);
// Safe absolute path of an existing non-root file or folder for deletion/Explorer, or empty.
std::filesystem::path ResolveEditorContentEntryForShell(
    const std::filesystem::path& contentRoot, const std::filesystem::path& relativeEntry);
```
`RenameEditorContentAsset` keeps its signature and delegates to `RenameEditorContentEntry`. `DeleteEditorContentAsset` stays (permanent file delete) for existing tests but the browser stops calling it.

- [ ] **Step 1: Add failing checks** in `ScriptEditorWorkflowTest.cpp` using the test's existing temp `content` directory and `Check(...)` helper:
  - `CreateEditorContentFolder(content, "", "", out, err)` → true, `out == "NewFolder"`; second call → `out == "NewFolder1"`.
  - Create `A`, `A/B`; `MoveEditorContentEntry(content, "A", "A/B", out, err)` → false and `A/B` still exists.
  - Write file `A/x.lua` and `y.lua`; `MoveEditorContentEntry(content, "y.lua", "A", out, err)` → true, `out == "A/y.lua"`, file exists at new place.
  - Write another root `x.lua`; `MoveEditorContentEntry(content, "x.lua", "A", ...)` → false (name exists), root `x.lua` still exists.
  - `RenameEditorContentEntry(content, "A/B", "C", err)` → true, `A/C` is a directory.
  - `RenameEditorContentEntry(content, "A", "..", err)` → false; `ResolveEditorContentEntryForShell(content, "")` and `(content, "../outside")` → empty.
- [ ] **Step 2: Build the test via its recipe and confirm it fails to compile/link** (`powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name ScriptEditorWorkflowTest`, after Engine.sln Debug|Win32 build).
- [ ] **Step 3: Implement** the five functions with the existing helpers (`IsSafeRelative`, `ResolveSafeContentEntry`, `IsWithin`, `HasReparsePoint`, `IsWithinPhysicalRoot`, `weakly_canonical`). Directories must pass the same reparse checks as files. Descendant check compares `lexically_normal` relative paths component-wise.
- [ ] **Step 4: Rebuild and run** the same command → all checks PASS. Also run `Test/RunStandaloneTests.ps1 -Name EditorMaterialEditTransactionTest` → PASS.
- [ ] **Step 5: Commit** `feat(editor): folder-aware content filesystem operations`.

### Task 2: Explorer-style Content Browser panel

**Files:**
- Create: `Engine/Editor/UI/FEditorContentBrowser.cpp` (move `EditorEngine::DrawContentBrowser` and `FEditorContentBrowser::Draw` here from `Engine/Editor/UI/FEditorPanels.cpp` lines ~1033-1185 and 1260; delete them there)
- Modify: `Engine/Editor/EditorEngine.h` (browser state members), `Engine/Editor/EditorEngine.cpp` (close the watcher handle on shutdown/destructor; OS file drop unchanged)
- Modify: six project/filter files to register `FEditorContentBrowser.cpp`

**Interfaces:**
- Consumes: Task 1 functions; existing `ScanContent`, `content_`, `contentFolders_`, `contentDir_`, `EditorWidgets::AssetTile/FilterChip`, `AssetGlyph/AssetColor`.
- Produces: `EditorEngine` members replacing the function-local statics: `std::string cbFolder_` (current folder, generic UTF-8 relative), `std::vector<std::string> cbBack_, cbForward_`, `std::string cbSelected_`, `std::string cbRenamePath_` (replaces `cbRename_` index; key rename by relative path), `std::string cbStatus_` (last error), `std::string cbPendingDelete_`, `HANDLE`-compatible watcher stored as `void* cbWatch_ = nullptr`, `std::string cbWatchDir_`, `double cbDirtyAt_ = -1`. A private `void NavigateContentFolder(const std::string& folder)` pushes history.

- [ ] **Step 1: Move the function unchanged** into the new file, register it in all six project files, build `Engine.sln` Debug|Win32 → succeeds. Commit `refactor(editor): move content browser into its own file`.
- [ ] **Step 2: Navigation.** Toolbar row: back / forward / up buttons (disabled when unavailable), then breadcrumb buttons `Content`, then each path component separated by `>`; clicking navigates. Tree click calls `NavigateContentFolder`.
- [ ] **Step 3: Direct-children grid.** With empty search: folder tiles for `contentFolders_` whose parent equals `cbFolder_` (category label `Folder`, folder glyph `u8""`, color `IM_COL32(201,163,90,255)`), shown only when chip is All, then files whose parent equals `cbFolder_`. With non-empty search: existing subtree behaviour, files only. Double-click folder tile → navigate.
- [ ] **Step 4: Folder and file actions.** Toolbar `New` popup gains `New Folder` (also in window context menu): `CreateEditorContentFolder(contentDir_, cbFolder_, "", out, err)`, rescan, set `cbRenamePath_ = out`. Context menu on folder tiles and tree rows: `Rename`, `Delete`, `Show in Explorer`. File tiles keep their existing items; `Rename` uses `RenameEditorContentEntry`; add `Show in Explorer`. `Show in Explorer`: `ShellExecuteW(nullptr, L"open", L"explorer.exe", L"/select,\"<abs>\"", ...)` for files, open the folder for folders, using `ResolveEditorContentEntryForShell`.
- [ ] **Step 5: Recycle-bin delete with confirmation.** `Delete` sets `cbPendingDelete_` and opens modal `Delete?` showing the name and, for folders, the number of files/folders inside (count via `recursive_directory_iterator`). Confirm → `SHFileOperationW` `FO_DELETE` with `FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI` on the path from `ResolveEditorContentEntryForShell` (double-NUL terminated wide string); non-zero result or `fAnyOperationsAborted` → `cbStatus_`. Then rescan. Link `Shell32.lib` via `#pragma comment(lib, "Shell32.lib")` in this file.
- [ ] **Step 6: Drag to move.** Folder tiles and file tiles of category World/Other become drag sources too: folders use payload `CONTENT_FOLDER`, World/Other files use `CONTENT_FILE`; both carry the same full-path format as existing payloads. Folder tiles, tree rows and breadcrumb segments are drop targets accepting `ASSET_MESH`, `ASSET_MAT`, `ASSET_TEX`, `ASSET_LUA`, `CONTENT_FILE`, `CONTENT_FOLDER`: convert payload path to Content-relative (`lexically_relative` against `fs::absolute(contentDir_)`, reject if it escapes), call `MoveEditorContentEntry`, record failure in `cbStatus_`, rescan after the loop. If the moved folder is `cbFolder_` or its ancestor, update `cbFolder_` to the new location.
- [ ] **Step 7: Automatic refresh.** At the top of `DrawContentBrowser`: (re)create the watcher when `cbWatchDir_ != contentDir_` with `FindFirstChangeNotificationW(abs, TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE)`; `WaitForSingleObject(h, 0) == WAIT_OBJECT_0` → `FindNextChangeNotification`, `cbDirtyAt_ = ImGui::GetTime()`. If `cbDirtyAt_ >= 0`, `ImGui::GetTime() - cbDirtyAt_ > 0.3` and `cbRenamePath_` is empty → rescan, `cbDirtyAt_ = -1`. After every rescan, if `cbFolder_` is not in `contentFolders_`, walk up to the nearest existing ancestor (root at worst). Close the handle (`FindCloseChangeNotification`) in `EditorEngine` shutdown/destructor.
- [ ] **Step 8: Status line.** Show `cbStatus_` in a dimmed red line under the grid with a small `x` to clear; set it from every failing operation (create, rename, move, delete).
- [ ] **Step 9: Build** `Engine.sln` Debug|Win32 → 0 errors; run `ScriptEditorWorkflowTest` and `EditorMaterialEditTransactionTest` → PASS.
- [ ] **Step 10: Visual evidence (orchestrator).** The implementer stops after Step 9 and reports. The orchestrator stages temp content (`Content/_cbtest/Meshes/` with a copy of `demo_cube.obj`, `Content/_cbtest/Textures/`, `Content/_cbtest/note.txt`), launches the editor, and takes screenshots of: root grid with folder tiles; inside `_cbtest` with breadcrumb `Content > _cbtest`; a folder created in Explorer appearing without pressing refresh. No capture hooks are added to product code. Temp content and images are removed afterwards and never committed.
- [ ] **Step 11: Commit** `feat(editor): explorer-style content browser`.
