#pragma once

#include "Material.h"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

class AActor;
class UMeshComponent;
class UScriptComponent;

using FEditorShellLauncher = std::function<bool(const std::filesystem::path&, const std::wstring&)>;
using FEditorShellVerbLauncher = std::function<bool(const std::filesystem::path&, const std::wstring&, const wchar_t*)>;
void SetEditorShellLauncherForTest(FEditorShellLauncher launcher);
void SetEditorShellVerbLauncherForTest(FEditorShellVerbLauncher launcher);
using FVisualStudioOpenForTest = std::function<bool(const std::filesystem::path&, const std::filesystem::path&, const std::vector<std::filesystem::path>&)>;
void SetVisualStudioOpenForTest(FVisualStudioOpenForTest open);
void SetVisualStudioDiscoveryForTest(const std::filesystem::path& executable, bool enabled);
bool StartVisualStudioDiscovery();
bool OpenWithShell(const std::filesystem::path& path, std::string& status);
std::filesystem::path ResolveEditorEngineRoot(const std::filesystem::path& projectRoot);
bool EditScriptWithShell(const std::filesystem::path& path, std::string& status);
bool EditScriptAtLine(const std::filesystem::path& path, int line, std::string& status);
bool OpenInVisualStudio(const std::filesystem::path& sln, const std::filesystem::path* file, std::string& status);

// Filesystem/editor operations kept independent from ImGui and OpenGL so the
// real authoring behavior can be exercised by focused tests.
struct FEditorContentAsset
{
    std::filesystem::path relativePath; // relative to the active Content root
    std::string category;
    std::string icon;
    bool codePageSupported = true;
};

struct FEditorScriptAssignment
{
    bool succeeded = false;
    bool changed = false;
    std::filesystem::path projectRelativePath;
    std::string validationMessage;
};

// Creates a script exclusively in an existing safe folder under Content/Scripts.
bool CreateEditorLuaScript(const std::filesystem::path& contentRoot,
    const std::filesystem::path& folder, const std::string& leaf, bool subsystem,
    std::filesystem::path& created, std::string& error);
// Call after opening the named popup in the current ImGui window.
bool DrawEditorLuaScriptDialog(const char* popup, const std::filesystem::path& contentRoot,
    const std::filesystem::path& folder, bool subsystem, std::filesystem::path& created,
    std::string& error);

std::vector<FEditorContentAsset> DiscoverEditorContent(const std::filesystem::path& contentRoot);
// Legacy mesh/material/texture loaders consume paths in the Windows code page.
bool EditorLegacyPathFromUtf8(const std::string& utf8Path, std::string& legacyPath);
std::filesystem::path ResolveEditorContentPath(
    const std::filesystem::path& contentRoot, const FEditorContentAsset& asset);
std::filesystem::path CopyEditorAssetToContent(
    const std::filesystem::path& selectedFile,
    const std::filesystem::path& contentRoot,
    bool& copied,
    std::string& error);
std::filesystem::path ResolveEditorContentFolder(const std::filesystem::path& root, const std::filesystem::path& relative);
bool CreateEditorContentFolder(const std::filesystem::path& root, const std::filesystem::path& parent, const std::filesystem::path& leaf, std::filesystem::path& out, std::string& error);
bool RenameEditorContentEntry(const std::filesystem::path& root, const std::filesystem::path& entry, const std::filesystem::path& leaf, std::string& error);
bool MoveEditorContentEntry(const std::filesystem::path& root, const std::filesystem::path& entry, const std::filesystem::path& destination, std::filesystem::path& out, std::string& error);
bool CopyEditorContentEntry(const std::filesystem::path& root, const std::filesystem::path& entry,
    const std::filesystem::path& destination, std::filesystem::path& out, std::string& error);
bool ImportEditorContentFile(const std::filesystem::path& root, const std::filesystem::path& source,
    const std::filesystem::path& destination, std::filesystem::path& out, std::string& error,
    std::vector<std::filesystem::path>* createdPaths = nullptr);
bool IsEditorImportReferenceAllowed(const std::filesystem::path& source, const std::filesystem::path& base,
    const std::string& text, std::filesystem::path& relative);
bool CreateEditorCppClass(const std::filesystem::path& projectRoot, const std::string& name,
    bool component, std::filesystem::path& header, std::string& error);
std::filesystem::path ResolveEditorContentEntryForShell(const std::filesystem::path& root, const std::filesystem::path& entry);
bool RenameEditorContentAsset(
    const std::filesystem::path& contentRoot,
    const FEditorContentAsset& asset,
    const std::filesystem::path& newLeaf,
    std::string& error);
bool DeleteEditorContentAsset(
    const std::filesystem::path& contentRoot,
    const FEditorContentAsset& asset,
    std::string& error);
std::filesystem::path SelectEditorScriptAsset(
    const std::filesystem::path& contentRoot,
    const std::vector<FEditorContentAsset>& assets,
    size_t assetIndex);
inline constexpr char EditorLuaAssetPayload[] = "ASSET_LUA";
const char* EditorContentDragPayloadType(const FEditorContentAsset& asset, bool eligibleScript);
std::filesystem::path EditorWorldNameFromPath(
    const std::filesystem::path& contentRoot, const std::filesystem::path& worldPath);
bool EditorWorldIsContentAsset(const std::filesystem::path& contentRoot, const std::filesystem::path& worldPath);
std::filesystem::path PrepareEditorWorldSavePath(
    const std::filesystem::path& contentRoot, const std::filesystem::path& contentRelativeStem);
bool ValidateEditorStartupWorld(const std::filesystem::path& contentRoot,
    const std::string& stem, std::string& error);
bool RemapEditorContentReference(const std::filesystem::path& contentRoot,
    const std::filesystem::path& from, const std::filesystem::path& to, std::string& reference);
bool SaveEditorStartupWorldOnly(const std::filesystem::path& iniFile, const std::string& value, std::string& error);
bool DeleteEditorPlaySnapshot(const std::filesystem::path& contentRoot, const std::filesystem::path& snapshot, std::string& error);
UScriptComponent* ScriptComponentAt(AActor& actor, size_t componentIndex) noexcept;

// Accepts an existing in-project Lua asset or copies an external Lua file into
// Content/Scripts. The callback runs immediately before the component changes
// (EditorEngine supplies PushUndo). Rejected choices never mutate the component.
FEditorScriptAssignment AssignEditorLuaScript(
    UScriptComponent& component,
    const std::filesystem::path& selectedFile,
    const std::filesystem::path& contentRoot,
    const std::function<void()>& beforeChange);
FEditorScriptAssignment ImportEditorLuaScript(const std::filesystem::path& selectedFile,
    const std::filesystem::path& contentRoot);

// Payload-free authoring state used by the inspector. Material owns potentially
// large decoded texture pixels, which must not be copied simply to draw widgets.
struct FEditorMaterialDraft
{
    glm::vec3 baseColor = glm::vec3(0.8f);
    float metallic = 0.0f;
    float specular = 0.5f;
    float roughness = 0.5f;
    float ao = 1.0f;
    float microOcclusion = 1.0f;
    glm::vec3 emissive = glm::vec3(0.0f);
    std::string diffuseTexPath;
    std::string normalTexPath, ormTexPath, emissiveTexPath, displacementTexPath;
    bool bTessellation = false;
    float displacementMagnitude = 4.0f;
    float displacementCenter = 0.5f;
    EWrapMode wrapMode = EWrapMode::Repeat;
    glm::vec2 uvTiling = glm::vec2(1.0f);
    EMaterialBlendMode blendMode = EMaterialBlendMode::Opaque;
    float opacity = 1.0f;
    bool rayTracedGlass = false;
    float refraction = 1.52f;
    glm::vec3 transmittanceColor = glm::vec3(1.0f);
    float transmittanceDistance = 1.0f;
    bool castRayTracedShadows = true;
    bool twoSided = false;

    void SetRayTracedGlass(bool enabled)
    {
        if (enabled && !rayTracedGlass) roughness = 0.045f;
        rayTracedGlass = enabled;
    }
};

FEditorMaterialDraft MakeEditorMaterialDraft(const Material& source);

// Commit authoring fields only after the caller captures pre-change state.
// Existing runtime texture payload remains resident unless reloadTexture is set.
// Component edits always become local overrides and never mutate their seed.
void CommitEditorMaterialEdit(Material& target, const FEditorMaterialDraft& edited,
                              bool reloadTexture, const std::function<void()>& beforeChange);
void CommitEditorComponentMaterialEdit(UMeshComponent& component,
                                       const FEditorMaterialDraft& edited,
                                       bool reloadTexture,
                                       const std::function<void()>& beforeChange);
