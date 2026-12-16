#pragma once
#include <string>
#include <cstdint>
#include <filesystem>
struct Material;

// ---------------------------------------------------------------------------
// UMaterial — shared material-asset resolver (the Material analogue of
// UMesh::Resolve). A `.material` is the engine-native, editable material asset
// (FArchive-serialized Material); `.mtl` (Wavefront) is also read.
//
// Resolve() caches by path and returns ONE shared Material* per path, so every
// UMeshComponent that references the same path points at the same instance —
// editing it (material editor / Details) updates every object that uses it. The
// cache owns the pointers (freed never; lifetime = process, like UMesh::Resolve).
// ---------------------------------------------------------------------------
namespace UMaterial
{
    // Shared material for a Content path (.material native / .mtl read).
    // All four texture slots are loaded as raw bytes for CPU/GPU use.
    // Returns nullptr only for an empty material path.
    Material* Resolve(const std::string& path);
    // Reopening refreshes the shared instance if the source changed. A read
    // failure leaves the previous material and loaded version intact.
    enum class EBeginEditResult { Ready, ReadFailed, ConversionTargetConflict };
    EBeginEditResult BeginEditing(const std::string& path);

    // Move or remove cached keys below a Content entry without destroying
    // materials that are still borrowed by live components.
    void RemapCachedPaths(const std::filesystem::path& from, const std::filesystem::path& to);

    // Write a Material to a native .material file (numeric + diffuseTexPath; the
    // texture pixels are not embedded). Refreshes the cache entry so the shared
    // instance and the file agree. Returns false on I/O failure.
    bool Save(const std::string& path, const Material& m);
    enum class EEditSaveResult { Saved, ChangedOnDisk, Failed };
    EEditSaveResult SaveEdited(const std::string& source, const Material& m, std::string& target);

    // Reload all texture slots. The cache uses path, file timestamp and size;
    // missing paths warn once per process and are retried when metadata changes.
    // Pixels stay raw; sampling applies the slot's color-space conversion.
    void LoadTexture(Material& m);
    // Override proxies own their pixel copies. Resident paths do not flush;
    // an uncached decode drains prior render work before stb image loading.
    void LoadTextureForDeserialization(Material& m);
    struct FTextureLoadStats { std::uint64_t decodes = 0, cacheHits = 0, flushes = 0, warnings = 0; };
    FTextureLoadStats TextureLoadStats();
}
