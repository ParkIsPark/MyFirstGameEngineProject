#pragma once
#include "../Core/EngineAPI.h"
#include <functional>
#include <string>
#include <string_view>
#include <filesystem>
#include "../Render/FRenderFeatures.h"

class UWorld;
class FArchive;
struct FPostProcessSettings;

// ---------------------------------------------------------------------------
// FWorldSerializer (P6) — .world save / load (text, section blocks).
//
// Format: WorldFormat / [World] (ShadingModel) / [Camera] (Position/Yaw/Pitch/
// Fov) / [Actor] (Type/Name/transform) followed by its [Component] children
// (each Type + its Serialize fields). Save iterates the scene; Load creates
// actors/components via the factories and Serialize(read), attaching each
// component under its actor's root, then wires typed pointers (mesh / light).
// Robust: malformed input never throws (FArchive contract).
// ---------------------------------------------------------------------------
namespace FWorldSerializer
{
    ENGINE_API void SerializePostProcess(FArchive& ar, FPostProcessSettings& settings);
    using FWarningSink = std::function<void(std::string_view)>;

    ENGINE_API std::string Save(UWorld& world);
    ENGINE_API bool        SaveToFile(UWorld& world, const char* path);
    ENGINE_API bool        SaveToFile(UWorld& world, const std::filesystem::path& path);
    ENGINE_API UWorld*     Load(const std::string& text, const FRenderFeatures& defaults = FRenderFeatures{}, bool deferLandscapeBuild = false); // caller owns
    ENGINE_API UWorld*     LoadForReload(const std::string& text, bool deferLandscapeBuild = false); // propagates component failures
    // Build a recovery world while the outgoing module is still loaded.
    ENGINE_API UWorld*     LoadWithoutModule(const std::string& text, FModuleHandle owner);
    ENGINE_API UWorld*     LoadFromFile(const char* path, const FRenderFeatures& defaults = FRenderFeatures{});
    ENGINE_API UWorld*     LoadFromFile(const std::filesystem::path& path, const FRenderFeatures& defaults = FRenderFeatures{});
    ENGINE_API UWorld*     LoadEditorFile(const std::filesystem::path& path, const FRenderFeatures& defaults = FRenderFeatures{});
    ENGINE_API UWorld*     LoadContainedFile(const std::filesystem::path& path, const std::filesystem::path& root, const FRenderFeatures& defaults = FRenderFeatures{});
    // Empty restores the default stderr diagnostic behavior.
    ENGINE_API void        SetWarningSink(FWarningSink sink);
    ENGINE_API void        SetAttachmentVisitCounterForTest(std::size_t* counter);
    ENGINE_API void        SetComponentMatchVisitCounterForTest(std::size_t* counter);
}
