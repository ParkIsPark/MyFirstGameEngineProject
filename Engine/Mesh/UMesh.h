#pragma once
#include "../Core/EngineAPI.h"
#include <vector>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <glm/glm.hpp>

#include "Vertex.h"
#include "Material.h"   // per-asset default material (moved out of deleted USurface)

struct URay;
class  BVH;
struct FMeshRenderData;
class UGPUMeshCache;

using FMeshAssetId = std::uint64_t;

// Generated only on the first patch draw of a geometry revision. An override
// belongs to the edge opposite this control point (next UV, previous UV).
struct FPatchVertex
{
    Vertex vertex;
    float overrideEdge = 0;
    glm::vec4 edgeUV{};
};

struct FMeshSection
{
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t materialSlot = 0;
};

// ---------------------------------------------------------------------------
// UMesh — triangle mesh asset (Unreal StaticMesh analogue).
//
// Owns CPU geometry (vertices + indices), a default Material, the analytic
// generators that replace SphereSurface / CubeSurface / PlaneSurface, and a
// brute-force ray-triangle intersect used for editor picking / queries
// (NOT a renderer — the CPU ray tracer is removed; GPU RT lives in GLSL).
//
// Shared by multiple actors through UMeshComponent (added in a later stage).
// ---------------------------------------------------------------------------
class ENGINE_API UMesh
{
public:
    // Source compatibility keeps geometry public. Call MarkGeometryDirty() or
    // FinalizeGeometry() after direct external writes so GPU/CPU derivatives
    // can observe the change.
    std::vector<Vertex>   vertices;
    std::vector<uint32_t> indices;   // 3 indices per triangle
    Material              material;   // per-asset default material

    UMesh();
    ~UMesh();                        // both out-of-line for unique_ptr<BVH> (incomplete)

    FMeshAssetId AssetId() const { return assetId_; }
    std::uint64_t GeometryRevision() const { return geometryRevision_; }
    bool LocalBounds(glm::vec3& minimum, glm::vec3& maximum) const;
    const std::vector<FMeshSection>& Sections() const { return sections_; }
    bool HasValidGeometry() const { return validGeometry_; }
    FMeshRenderData* RenderData() const { return renderData_.get(); }
    void MarkGeometryDirty();
    void FinalizeGeometry();
    // Caller must first drain all rendering commands before mutating geometry.
    void FinalizeGeometryAfterFlush();
    // For meshes with unchanged topology and unique positions; caller flushes
    // and updates displacement attributes on the modified vertices first.
    void MarkUniqueVertexPositionsDirtyAfterFlush(std::size_t first, std::size_t count);
    bool VertexRangeSince(std::uint64_t revision, std::size_t& first, std::size_t& count) const;
    void SetInteractiveEditing(bool editing);
    bool IsInteractiveEditing() const { return interactiveEditing_; }
    uint32_t WeldedPositionId(uint32_t index) const { return positionIds_[index]; }
    void BuildPatchGeometry(std::vector<FPatchVertex>& points, std::vector<uint32_t>& elements) const;
    // Rebuilds CPU tangents; call FinalizeGeometry after editing an existing mesh.
    void GenerateTangents();

    int triangleCount() const { return static_cast<int>(indices.size()) / 3; }

    // Optional acceleration structure. BuildBVH() builds it; intersect() then
    // traverses it instead of brute-forcing all triangles.
    std::unique_ptr<BVH> bvh;
    void BuildBVH();

    // -------- static generators (analytic-shape replacements) --------
    // GenerateSphere reproduces the EXACT vertex order / index rules of the
    // course-provided sphere_scene.cpp so the rasterizer output matches the
    // reference image pixel-for-pixel:
    //   vertices = (segH-2)*segW + 2     (default 32x16 -> 450)
    //   triangles = (segH-2)*(segW-1)*2  (default 32x16 -> 868)
    // A new asset identity with copied finalized topology and no GPU/BVH state.
    static std::unique_ptr<UMesh> CloneFinalizedGeometry(const UMesh& source);
    static UMesh* GenerateSphere(float radius, int segW = 32, int segH = 16);
    static UMesh* GenerateCube(const glm::vec3& halfExtents);
    static UMesh* GeneratePlane(const glm::vec2& size);

    // -------- CPU geometric query (picking; not a render path) --------
    // Closest ray-triangle hit. The ray is transformed into mesh-local space
    // by inverse(worldMat); pass identity for an already-local ray.
    // On hit, returns t (along the ORIGINAL ray), triangle index, and the
    // barycentric (u, v) of that triangle.
    bool intersect(const URay& ray, const glm::mat4& worldMat,
                   float& outT, int& outTri, float& outU, float& outV) const;
    bool intersectInRange(const URay& ray, const glm::mat4& worldMat, float minT, float maxT,
                          float& outT, int& outTri, float& outU, float& outV,
                          const std::function<bool(int)>& acceptsTriangle = {}) const;

    // Interpolated attributes at a (triangle, barycentric) location.
    glm::vec3 getNormalAt(int triId, float u, float v) const;
    glm::vec2 getUVAt(int triId, float u, float v) const;

    // -------- material slots (P3) --------
    // `material` above stays the single/default material (== slot 0). For
    // multi-material meshes, `materials` holds the slots and `triMaterial`
    // maps each triangle to a slot. Single-material meshes leave both empty
    // and keep using `material` (backward compatible).
    std::vector<Material> materials;     // slots (empty -> use `material`)
    std::vector<uint32_t> triMaterial;   // per-triangle slot index (empty -> slot 0)

    const Material& materialForTri(int tri) const;

    // -------- .mesh binary asset I/O (P3) --------
    // Geometry + material slots (texture stored as path, not pixels). BVH is
    // NOT stored; rebuild via BuildBVH() after load. Robust: returns false /
    // nullptr on bad file, never throws.
    bool          SaveBinary(const char* path) const;
    static UMesh* LoadBinary(const char* path);

    // Merge per-material parts (e.g. UObjImporter::LoadMulti) into one mesh
    // with one slot per part + per-triangle slot indices. Caller owns result.
    static UMesh* MergeWithSlots(const std::vector<UMesh*>& parts);

    // Resolve a mesh reference to a cached, shared asset: a procedural
    // descriptor ("Sphere r segW segH" / "Cube hx hy hz" / "Plane sx sy") or a
    // content path to a .mesh. Same ref returns the same instance. nullptr if
    // unresolvable. (The cache owns these; do not delete the result.)
    static UMesh* Resolve(const std::string& ref);
    static void InvalidateResolved(const std::string& ref);
    // Empty for meshes owned elsewhere (for example landscape and previews).
    static std::shared_ptr<UMesh> PinResolved(UMesh* mesh);

private:
    void MarkGeometryDirtyAfterFlush();
    friend class UGPUMeshCache;
    mutable std::unique_ptr<FMeshRenderData> renderData_;
    const FMeshAssetId assetId_;
    std::uint64_t geometryRevision_ = 1;
    mutable std::mutex boundsMutex_;
    mutable std::uint64_t cachedBoundsRevision_ = 0;
    mutable glm::vec3 cachedBoundsMin_{0.f}, cachedBoundsMax_{0.f};
    mutable bool cachedHasBounds_ = false;
    std::vector<FMeshSection> sections_;
    std::vector<uint32_t> positionIds_;
    bool validGeometry_ = false;
    struct FVertexEdit { std::uint64_t revision; std::size_t first, count; };
    std::vector<FVertexEdit> vertexEdits_;
    bool interactiveEditing_ = false;
};
