#include "MaterialShading.h"
#include "FMeshRenderData.h"
#include "../Render/RenderingThread.h"
#include "UMesh.h"
#include "UMaterial.h"
#include "URay.h"
#include "BVH.h"
#include "UObjImporter.h"
#include "UFbxImporter.h"
#include "FEnginePaths.h"
#include "stb_image.h"
#include <filesystem>
#include <algorithm>
#include <cstdio>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cctype>
#include <cmath>
#include <limits>
#include <fstream>
#include <cstdint>
#include <cstring>
#include <sstream>
#include <unordered_map>
#include <atomic>
#include <stdexcept>
#include <numeric>

namespace
{
std::atomic<FMeshAssetId> GNextMeshAssetId{1};

FMeshAssetId NextMeshAssetId()
{
    FMeshAssetId current = GNextMeshAssetId.load(std::memory_order_relaxed);
    for (;;)
    {
        if (current == 0)
            throw std::overflow_error("UMesh asset ID space exhausted");

        const FMeshAssetId next = current + 1;
        if (GNextMeshAssetId.compare_exchange_weak(
                current, next, std::memory_order_relaxed, std::memory_order_relaxed))
            return current;
    }
}
// A single direction and edge height are needed even when a hard edge or
// texture seam is represented by several independent shading vertices.
void BuildDisplacementVertices(std::vector<Vertex>& vertices, std::vector<uint32_t>& ids)
{
    struct FPosition {
        float x, y, z;
        bool operator==(const FPosition& p) const { return x == p.x && y == p.y && z == p.z; }
    };
    struct FHash {
        size_t operator()(const FPosition& p) const {
            const std::hash<float> hash;
            return (hash(p.x) * 31u + hash(p.y)) * 31u + hash(p.z);
        }
    };
    struct FWeld {
        glm::vec3 sum{0}, direction{0};
        uint32_t first = 0;
    };
    std::unordered_map<FPosition, FWeld, FHash> groups;
    groups.reserve(vertices.size());
    ids.resize(vertices.size());
    for (size_t i = 0; i < vertices.size(); ++i) {
        const auto& v = vertices[i];
        FPosition p{v.position.x, v.position.y, v.position.z};
        // The duplicate longitude in GenerateSphere has sin(2*pi) roundoff.
        // Collapse it only onto a matching u=0 vertex, leaving the ordinary
        // vertex stream and the serialized order/positions bit-for-bit intact.
        if (v.uv.x == 1.f && std::abs(p.z) <= 2.f * std::numeric_limits<float>::epsilon() * std::abs(p.x)) {
            const auto seam = groups.find({p.x, p.y, 0.f});
            if (seam != groups.end() && vertices[seam->second.first].uv == glm::vec2(0, v.uv.y))
                p.z = 0.f;
        }
        auto entry = groups.try_emplace(p);
        auto& weld = entry.first->second;
        if (entry.second) weld.first = static_cast<uint32_t>(i);
        ids[i] = weld.first;
        const float len = glm::length(v.normal);
        if (len > 1.e-10f) {
            const auto n = v.normal / len;
            if (glm::dot(weld.direction, weld.direction) == 0.f) weld.direction = n;
            weld.sum += n;
        }
    }
    for (auto& entry : groups) {
        auto& weld = entry.second;
        const float len = glm::length(weld.sum);
        if (len > 1.e-6f) weld.direction = weld.sum / len;
        vertices[weld.first].displacementNormal = weld.direction;
    }
    for (size_t i = 0; i < vertices.size(); ++i) {
        vertices[i].displacementNormal = vertices[ids[i]].displacementNormal;
        vertices[i].displacementUV = vertices[ids[i]].uv;
    }
}
} // namespace

UMesh::UMesh()
    : assetId_(NextMeshAssetId())
{
}
UMesh::~UMesh()
{
    if (IsRenderingThreadRunning() && !IsInRenderingThread()) FlushRenderingCommands();
}

bool UMesh::LocalBounds(glm::vec3& minimum, glm::vec3& maximum) const
{
    std::lock_guard<std::mutex> lock(boundsMutex_);
    if (cachedBoundsRevision_ != geometryRevision_) {
        cachedHasBounds_=!vertices.empty();
        if (cachedHasBounds_) {
            cachedBoundsMin_=cachedBoundsMax_=vertices.front().position;
            for (const auto& vertex:vertices) { cachedBoundsMin_=glm::min(cachedBoundsMin_,vertex.position); cachedBoundsMax_=glm::max(cachedBoundsMax_,vertex.position); }
        }
        cachedBoundsRevision_=geometryRevision_;
    }
    minimum=cachedBoundsMin_; maximum=cachedBoundsMax_;
    return cachedHasBounds_;
}

std::unique_ptr<UMesh> UMesh::CloneFinalizedGeometry(const UMesh& source)
{
    if (!source.validGeometry_) throw std::logic_error("Cannot clone unfinalized geometry");
    auto result=std::make_unique<UMesh>();
    result->vertices=source.vertices; result->indices=source.indices;
    result->material=source.material; result->materials=source.materials; result->triMaterial=source.triMaterial;
    result->sections_=source.sections_; result->positionIds_=source.positionIds_;
    result->validGeometry_=source.validGeometry_; result->interactiveEditing_=source.interactiveEditing_;
    return result;
}

void UMesh::MarkGeometryDirty()
{
    FlushRenderingCommands();
    MarkGeometryDirtyAfterFlush();
}

void UMesh::MarkGeometryDirtyAfterFlush()
{
    vertexEdits_.clear();
    if (geometryRevision_ == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("UMesh geometry revision exhausted");
    const std::size_t triangles = indices.size() / 3;
    if (!triMaterial.empty() && triangles) {
        std::vector<std::size_t> order(triangles);
        std::iota(order.begin(), order.end(), 0);
        auto slot = [&](std::size_t i) {
            const std::uint32_t value = i < triMaterial.size() ? triMaterial[i] : 0;
            return value < materials.size() ? value : 0u;
        };
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return slot(a) < slot(b); });
        std::vector<std::uint32_t> sortedIndices; sortedIndices.reserve(indices.size());
        std::vector<std::uint32_t> sortedSlots; sortedSlots.reserve(triangles);
        for (std::size_t i : order) {
            sortedIndices.insert(sortedIndices.end(), indices.begin() + i * 3, indices.begin() + i * 3 + 3);
            sortedSlots.push_back(slot(i));
        }
        sortedIndices.insert(sortedIndices.end(), indices.begin() + triangles * 3, indices.end());
        indices.swap(sortedIndices); triMaterial.swap(sortedSlots);
    }
    sections_.clear();
    if (indices.size() % 3 == 0) {
        for (std::size_t i = 0; i < triangles; ++i) {
            const std::uint32_t slot = triMaterial.empty() ? 0u : triMaterial[i];
            if (sections_.empty() || sections_.back().materialSlot != slot)
                sections_.push_back({static_cast<std::uint32_t>(i * 3), 0, slot});
            sections_.back().indexCount += 3;
        }
    }
    validGeometry_ = !vertices.empty() && !indices.empty() && indices.size() % 3 == 0 &&
        indices.size() <= static_cast<std::size_t>(std::numeric_limits<int>::max()) &&
        std::all_of(indices.begin(), indices.end(), [&](std::uint32_t i) { return i < vertices.size(); });
    if (validGeometry_) BuildDisplacementVertices(vertices, positionIds_);
    else positionIds_.clear();
    bvh.reset();
    ++geometryRevision_;
}

void UMesh::BuildPatchGeometry(std::vector<FPatchVertex>& points, std::vector<uint32_t>& elements) const
{
    if (!validGeometry_ || positionIds_.size() != vertices.size())
        throw std::logic_error("Displacement needs finalized geometry");
    points.clear();
    points.reserve(vertices.size());
    elements = indices;
    bool split = false;
    for (size_t i = 0; i < vertices.size(); ++i) {
        points.push_back({vertices[i]});
        points.back().vertex.position = vertices[positionIds_[i]].position;
        split |= positionIds_[i] != i;
    }
    if (!split) return;

    // Never interpolate corner representatives from unrelated UV charts.
    // The first incident face supplies BOTH endpoints of each welded edge.
    // Matching faces (including internal diagonals) retain their local UVs.
    std::unordered_map<uint64_t, glm::vec4> charts;
    for (size_t t = 0; t < indices.size(); t += 3) {
        for (int e = 0; e < 3; ++e) {
            const auto a = indices[t + (e + 1) % 3], b = indices[t + (e + 2) % 3];
            const auto i = positionIds_[a], j = positionIds_[b];
            const uint64_t key = (uint64_t(std::min(i,j)) << 32) | std::max(i,j);
            const glm::vec4 local(vertices[a].uv, vertices[b].uv);
            const auto flip = [](glm::vec4 uv) { return glm::vec4(uv.z, uv.w, uv.x, uv.y); };
            const auto& chart = charts.try_emplace(key, i < j ? local : flip(local)).first->second;
            const auto pair = i < j ? chart : flip(chart);
            if (pair == local) continue;
            // Split only the control point carrying a different edge chart.
            auto copy = points[indices[t + e]];
            copy.overrideEdge = 1.f;
            copy.edgeUV = pair;
            elements[t + e] = static_cast<uint32_t>(points.size());
            points.push_back(copy);
        }
    }
}

void UMesh::FinalizeGeometry()
{
    MarkGeometryDirty();
}

void UMesh::FinalizeGeometryAfterFlush()
{
    MarkGeometryDirtyAfterFlush();
}
void UMesh::MarkUniqueVertexPositionsDirtyAfterFlush(std::size_t first, std::size_t count)
{
    if (geometryRevision_ == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("UMesh geometry revision exhausted");
    if (!validGeometry_ || positionIds_.size() != vertices.size() || first>vertices.size() || count>vertices.size()-first || !count)
        throw std::logic_error("Partial update requires finalized topology and a valid range");
    bvh.reset();
    ++geometryRevision_;
    vertexEdits_.push_back({geometryRevision_,first,count});
    if(vertexEdits_.size()>64) vertexEdits_.erase(vertexEdits_.begin());
}
bool UMesh::VertexRangeSince(std::uint64_t revision, std::size_t& first, std::size_t& count) const
{
    if (revision>=geometryRevision_ || vertexEdits_.empty() || vertexEdits_.front().revision>revision+1) return false;
    std::uint64_t expected=revision+1; std::size_t begin=vertices.size(), end=0;
    for(const auto& edit:vertexEdits_) if(edit.revision>=expected) {
        if(edit.revision!=expected) return false;
        begin=std::min(begin,edit.first); end=std::max(end,edit.first+edit.count); ++expected;
    }
    if(expected!=geometryRevision_+1 || end<=begin) return false;
    first=begin; count=end-begin; return true;
}
void UMesh::SetInteractiveEditing(bool editing)
{
    if(interactiveEditing_==editing) return;
    FlushRenderingCommands(); interactiveEditing_=editing;
}


// Accumulate UV derivatives in index order, then orthogonalize against the normal.
void UMesh::GenerateTangents()
{
    std::vector<glm::vec3> tangents(vertices.size(), glm::vec3(0));
    std::vector<glm::vec3> bitangents(vertices.size(), glm::vec3(0));
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const auto a = indices[i], b = indices[i+1], c = indices[i+2];
        if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size()) continue;
        const glm::vec3 e1 = vertices[b].position - vertices[a].position;
        const glm::vec3 e2 = vertices[c].position - vertices[a].position;
        const glm::vec2 d1 = vertices[b].uv - vertices[a].uv;
        const glm::vec2 d2 = vertices[c].uv - vertices[a].uv;
        const float determinant = d1.x*d2.y - d1.y*d2.x;
        if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12f) continue;
        const glm::vec3 t = (e1*d2.y - e2*d1.y) / determinant;
        const glm::vec3 bt = (e2*d1.x - e1*d2.x) / determinant;
        for (auto index : {a,b,c}) { tangents[index] += t; bitangents[index] += bt; }
    }
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        glm::vec3 n = vertices[i].normal;
        const float n2 = glm::dot(n,n);
        n = std::isfinite(n2) && n2 > 1e-20f ? n / std::sqrt(n2) : glm::vec3(0,1,0);
        glm::vec3 t = tangents[i] - n * glm::dot(n,tangents[i]);
        const float t2 = glm::dot(t,t);
        if (!std::isfinite(t2) || t2 < 1e-20f) {
            const glm::vec3 axis = std::abs(n.x) < 0.9f ? glm::vec3(1,0,0) : glm::vec3(0,1,0);
            t = glm::normalize(axis - n * glm::dot(axis,n));
        } else t /= std::sqrt(t2);
        const float handedness = glm::dot(glm::cross(n,t),bitangents[i]) < 0 ? -1.0f : 1.0f;
        vertices[i].tangent = glm::vec4(t, handedness);
    }
}

void UMesh::BuildBVH()
{
    bvh = std::make_unique<BVH>();
    bvh->Build(*this);
}

// ---------------------------------------------------------------------------
// GenerateSphere — same vertex order + index rule as course sphere_scene.cpp.
//   width = segW, height = segH.
//   positions scaled by `radius`; normals are the unit sphere directions.
// ---------------------------------------------------------------------------
UMesh* UMesh::GenerateSphere(float radius, int segW, int segH)
{
    const int width  = segW;
    const int height = segH;
    UMesh* m = new UMesh();

    const int nVerts = (height - 2) * width + 2;
    m->vertices.resize(nVerts);

    const float PI = glm::pi<float>();

    int t = 0;
    for (int j = 1; j < height - 1; ++j)
    {
        for (int i = 0; i < width; ++i)
        {
            const float theta = static_cast<float>(j) / (height - 1) * PI;
            const float phi   = static_cast<float>(i) / (width  - 1) * PI * 2.0f;

            const float x =  sinf(theta) * cosf(phi);
            const float y =  cosf(theta);
            const float z = -sinf(theta) * sinf(phi);

            const glm::vec3 dir(x, y, z);   // unit direction
            Vertex& v   = m->vertices[t];
            v.position  = dir * radius;
            v.normal    = dir;
            v.uv        = glm::vec2(phi / (2.0f * PI), theta / PI);
            ++t;
        }
    }

    // Two poles (north then south) — indices (height-2)*width and +1.
    m->vertices[t].position = glm::vec3(0.0f,  1.0f, 0.0f) * radius;
    m->vertices[t].normal   = glm::vec3(0.0f,  1.0f, 0.0f);
    m->vertices[t].uv       = glm::vec2(0.5f, 0.0f);
    ++t;
    m->vertices[t].position = glm::vec3(0.0f, -1.0f, 0.0f) * radius;
    m->vertices[t].normal   = glm::vec3(0.0f, -1.0f, 0.0f);
    m->vertices[t].uv       = glm::vec2(0.5f, 1.0f);
    ++t;

    auto push = [&](int a, int b, int c)
    {
        m->indices.push_back(static_cast<uint32_t>(a));
        m->indices.push_back(static_cast<uint32_t>(b));
        m->indices.push_back(static_cast<uint32_t>(c));
    };

    for (int j = 0; j < height - 3; ++j)
    {
        for (int i = 0; i < width - 1; ++i)
        {
            push(j * width + i,       (j + 1) * width + (i + 1), j * width + (i + 1));
            push(j * width + i,       (j + 1) * width + i,       (j + 1) * width + (i + 1));
        }
    }
    for (int i = 0; i < width - 1; ++i)
    {
        push((height - 2) * width,     i,                         i + 1);
        push((height - 2) * width + 1, (height - 3) * width + (i + 1), (height - 3) * width + i);
    }

    m->GenerateTangents();
    // The duplicated longitude vertices share a basis across the UV seam.
    for (int j = 0; j < height - 2; ++j) {
        Vertex& first = m->vertices[j * width];
        Vertex& last = m->vertices[j * width + width - 1];
        const glm::vec3 sum = glm::vec3(first.tangent) + glm::vec3(last.tangent);
        if (glm::dot(sum, sum) > 1e-20f) {
            const glm::vec3 t = glm::normalize(sum);
            first.tangent = glm::vec4(t, first.tangent.w);
            last.tangent = glm::vec4(t, first.tangent.w);
        }
    }
    m->FinalizeGeometry();
    return m;
}

// ---------------------------------------------------------------------------
// GenerateCube — 6 faces, 4 verts each (per-face normals, no sharing).
// ---------------------------------------------------------------------------
UMesh* UMesh::GenerateCube(const glm::vec3& h)
{
    UMesh* m = new UMesh();

    struct Face { glm::vec3 n, u, v; };
    const Face faces[6] = {
        { { 1, 0, 0}, { 0, 0, 1}, {0, 1,  0} }, // +X
        { {-1, 0, 0}, { 0, 0,-1}, {0, 1,  0} }, // -X
        { { 0, 1, 0}, { 1, 0, 0}, {0, 0,  1} }, // +Y
        { { 0,-1, 0}, { 1, 0, 0}, {0, 0, -1} }, // -Y
        { { 0, 0, 1}, {-1, 0, 0}, {0, 1,  0} }, // +Z
        { { 0, 0,-1}, { 1, 0, 0}, {0, 1,  0} }, // -Z
    };

    uint32_t base = 0;
    for (const Face& f : faces)
    {
        const glm::vec3 c = f.n * h;   // face center
        const glm::vec3 U = f.u * h;   // half-edge along u
        const glm::vec3 V = f.v * h;   // half-edge along v

        m->vertices.push_back({ c - U - V, f.n, {0.0f, 0.0f} });
        m->vertices.push_back({ c + U - V, f.n, {1.0f, 0.0f} });
        m->vertices.push_back({ c + U + V, f.n, {1.0f, 1.0f} });
        m->vertices.push_back({ c - U + V, f.n, {0.0f, 1.0f} });

        m->indices.push_back(base + 0); m->indices.push_back(base + 2); m->indices.push_back(base + 1);
        m->indices.push_back(base + 0); m->indices.push_back(base + 3); m->indices.push_back(base + 2);
        base += 4;
    }
    m->GenerateTangents();
    m->FinalizeGeometry();
    return m;
}

// ---------------------------------------------------------------------------
// GeneratePlane — horizontal quad on the XZ plane, normal +Y, centered.
//   size = full extent in (x, z); UV spans [0,1].
// ---------------------------------------------------------------------------
UMesh* UMesh::GeneratePlane(const glm::vec2& size)
{
    UMesh* m = new UMesh();
    const float sx = size.x * 0.5f;
    const float sz = size.y * 0.5f;
    const glm::vec3 n(0.0f, 1.0f, 0.0f);

    m->vertices = {
        { {-sx, 0.0f, -sz}, n, {0.0f, 0.0f} },
        { { sx, 0.0f, -sz}, n, {1.0f, 0.0f} },
        { { sx, 0.0f,  sz}, n, {1.0f, 1.0f} },
        { {-sx, 0.0f,  sz}, n, {0.0f, 1.0f} },
    };
    m->indices = { 0, 2, 1, 0, 3, 2 };
    m->GenerateTangents();
    m->FinalizeGeometry();
    return m;
}

// ---------------------------------------------------------------------------
// Möller-Trumbore ray-triangle intersection (local space).
// ---------------------------------------------------------------------------
static bool rayTriangle(const glm::vec3& ro, const glm::vec3& rd,
                        const glm::vec3& v0, const glm::vec3& v1, const glm::vec3& v2,
                        float& t, float& u, float& v)
{
    const glm::vec3 e1 = v1 - v0;
    const glm::vec3 e2 = v2 - v0;
    const glm::vec3 p  = glm::cross(rd, e2);
    const float det    = glm::dot(e1, p);
    if (fabsf(det) < 1e-8f) return false;

    const float inv = 1.0f / det;
    const glm::vec3 s = ro - v0;
    u = glm::dot(s, p) * inv;
    if (u < 0.0f || u > 1.0f) return false;

    const glm::vec3 q = glm::cross(s, e1);
    v = glm::dot(rd, q) * inv;
    if (v < 0.0f || u + v > 1.0f) return false;

    t = glm::dot(e2, q) * inv;
    return t > 1e-4f;   // avoid self-intersection
}

bool UMesh::intersect(const URay& ray, const glm::mat4& worldMat,
                      float& outT, int& outTri, float& outU, float& outV) const
{
    return intersectInRange(ray, worldMat, 0.f, std::numeric_limits<float>::max(), outT, outTri, outU, outV);
}

bool UMesh::intersectInRange(const URay& ray, const glm::mat4& worldMat, float minT, float maxT,
                             float& outT, int& outTri, float& outU, float& outV,
                             const std::function<bool(int)>& acceptsTriangle) const
{
    const glm::mat4 inv = glm::inverse(worldMat);
    const glm::vec3 ro  = glm::vec3(inv * glm::vec4(ray.origin,    1.0f));
    const glm::vec3 rd  = glm::vec3(inv * glm::vec4(ray.direction, 0.0f));

    // Accelerated path: traverse the BVH (mesh-local space) when built.
    if (bvh && !bvh->empty())
    {
        const URay localRay(ro, rd);
        return bvh->IntersectInRange(localRay, *this, minT, maxT, outT, outTri, outU, outV, acceptsTriangle);
    }

    float closest = maxT;
    bool  hit     = false;

    const int nTri = triangleCount();
    for (int tri = 0; tri < nTri; ++tri)
    {
        const glm::vec3& v0 = vertices[indices[3 * tri + 0]].position;
        const glm::vec3& v1 = vertices[indices[3 * tri + 1]].position;
        const glm::vec3& v2 = vertices[indices[3 * tri + 2]].position;

        float t, u, v;
        if (rayTriangle(ro, rd, v0, v1, v2, t, u, v) && t >= minT && t <= closest &&
            (!acceptsTriangle || acceptsTriangle(tri)))
        {
            closest = t;
            outTri  = tri;
            outU    = u;
            outV    = v;
            hit     = true;
        }
    }

    outT = closest;
    return hit;
}

glm::vec3 UMesh::getNormalAt(int triId, float u, float v) const
{
    const glm::vec3& n0 = vertices[indices[3 * triId + 0]].normal;
    const glm::vec3& n1 = vertices[indices[3 * triId + 1]].normal;
    const glm::vec3& n2 = vertices[indices[3 * triId + 2]].normal;
    return glm::normalize((1.0f - u - v) * n0 + u * n1 + v * n2);
}

glm::vec2 UMesh::getUVAt(int triId, float u, float v) const
{
    const glm::vec2& t0 = vertices[indices[3 * triId + 0]].uv;
    const glm::vec2& t1 = vertices[indices[3 * triId + 1]].uv;
    const glm::vec2& t2 = vertices[indices[3 * triId + 2]].uv;
    return (1.0f - u - v) * t0 + u * t1 + v * t2;
}

// ---------------------------------------------------------------------------
// Material slots
// ---------------------------------------------------------------------------
const Material& UMesh::materialForTri(int tri) const
{
    if (materials.empty()) return material;
    int idx = (tri >= 0 && tri < (int)triMaterial.size()) ? (int)triMaterial[tri] : 0;
    if (idx < 0 || idx >= (int)materials.size()) idx = 0;
    return materials[idx];
}

namespace
{
// The renderer's thread queue can already be gone during static destruction.
// Keep the cache itself alive until process exit; invalidated assets are still
// reclaimed as soon as their last component or render snapshot releases them.
auto& resolvedMeshes = *new std::unordered_map<std::string, std::shared_ptr<UMesh>>;
auto& resolvedMeshOwners = *new std::unordered_map<UMesh*, std::weak_ptr<UMesh>>;
std::string MeshKey(const std::string& ref)
{
    std::string key = ref;
    if (!FEnginePaths::IsEngineVirtualPath(ref))
    {
        const auto path = FEnginePaths::RelativeOrAbsolute(ref, std::filesystem::current_path());
        key = path.generic_string();
    }
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return key;
}
void LoadMeshTexture(Material& material)
{
    if ((!material.diffuseTexPath.empty() && material.texData.empty()) ||
        (!material.normalTexPath.empty() && material.normalPixels.data.empty()) ||
        (!material.ormTexPath.empty() && material.ormPixels.data.empty()) ||
        (!material.emissiveTexPath.empty() && material.emissivePixels.data.empty()) ||
        (!material.displacementTexPath.empty() && material.displacementPixels.data.empty()))
        UMaterial::LoadTexture(material);
}
}

void UMesh::InvalidateResolved(const std::string& ref)
{
    // Existing components may still reference the old asset.
    resolvedMeshes.erase(MeshKey(ref));
}

std::shared_ptr<UMesh> UMesh::PinResolved(UMesh* mesh)
{
    auto it = resolvedMeshOwners.find(mesh);
    return it == resolvedMeshOwners.end() ? std::shared_ptr<UMesh>() : it->second.lock();
}

UMesh* UMesh::Resolve(const std::string& ref)
{
    if (ref.empty()) return nullptr;
    std::istringstream is(ref);
    std::string kind; is >> kind;
    const bool descriptor = kind == "Sphere" || kind == "Cube" || kind == "Plane";
    const std::string key = descriptor ? ref : MeshKey(ref);
    auto it = resolvedMeshes.find(key);
    if (it != resolvedMeshes.end()) return it->second.get();

    UMesh* m = nullptr;
    if (kind == "Sphere")
    {
        float r = 1.0f; int sw = 32, sh = 16;
        is >> r >> sw >> sh;
        m = GenerateSphere(r, sw > 0 ? sw : 32, sh > 0 ? sh : 16);
    }
    else if (kind == "Cube")
    {
        glm::vec3 h(1.0f); is >> h.x >> h.y >> h.z;
        m = GenerateCube(h);
    }
    else if (kind == "Plane")
    {
        glm::vec2 size(1.0f); is >> size.x >> size.y;
        m = GeneratePlane(size);
    }
    else
    {
        const bool enginePath = FEnginePaths::IsEngineVirtualPath(ref);
        const std::string path = enginePath ? FEnginePaths::ResolveEngineContent(ref) : ref;
        std::string ext = std::filesystem::path(ref).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!path.empty())
        {
            if (ext == ".obj") {
                std::vector<UMesh*> parts = UObjImporter::LoadMulti(path.c_str());
                try { if (!parts.empty()) m = MergeWithSlots(parts); }
                catch (...) { for (UMesh* part : parts) delete part; throw; }
                for (UMesh* part : parts) delete part;
            }
            else if (ext == ".fbx")
            {
                std::vector<UMesh*> parts = UFbxImporter::Load(path.c_str());
                if (!parts.empty()) m = MergeWithSlots(parts);
                for (UMesh* part : parts) delete part;
            }
            else if (ext == ".mesh") m = LoadBinary(path.c_str());
        }
        if (!m && enginePath)
        {
            std::printf("[Mesh] basic shape asset unavailable: %s; generating fallback\n", ref.c_str());
            if (key == "/engine/basicshapes/cube.mesh") m = GenerateCube(glm::vec3(1.0f));
            else if (key == "/engine/basicshapes/plane.mesh") m = GeneratePlane(glm::vec2(5.0f));
            else if (key == "/engine/basicshapes/sphere.mesh") m = GenerateSphere(1.0f, 28, 14);
        }
    }
    if (m)
    {
        LoadMeshTexture(m->material);
        for (Material& slot : m->materials) LoadMeshTexture(slot);
        for (auto owner = resolvedMeshOwners.begin(); owner != resolvedMeshOwners.end(); )
            if (owner->second.expired()) owner = resolvedMeshOwners.erase(owner); else ++owner;
        auto owner = std::shared_ptr<UMesh>(m);
        resolvedMeshOwners[m] = owner;
        resolvedMeshes[key] = std::move(owner);
    }
    return m;
}

UMesh* UMesh::MergeWithSlots(const std::vector<UMesh*>& parts)
{
    UMesh* m = new UMesh();
    for (size_t p = 0; p < parts.size(); ++p)
    {
        const UMesh* src = parts[p];
        if (!src) continue;
        const uint32_t base = (uint32_t)m->vertices.size();
        for (const Vertex& v : src->vertices) m->vertices.push_back(v);
        for (uint32_t i : src->indices)       m->indices.push_back(i + base);
        m->materials.push_back(src->material);
        const int tris = src->triangleCount();
        for (int t = 0; t < tris; ++t) m->triMaterial.push_back((uint32_t)m->materials.size() - 1);
    }
    if (!m->materials.empty()) m->material = m->materials[0];
    if (!m->vertices.empty() || !m->indices.empty()) m->FinalizeGeometry();
    return m;
}

// ---------------------------------------------------------------------------
// .mesh binary I/O   (magic 'UMSH', version 6; versions 1 through 5 remain readable)
// ---------------------------------------------------------------------------
namespace
{
    template <class T> void wr(std::ostream& o, const T& v) { o.write(reinterpret_cast<const char*>(&v), sizeof(T)); }
    template <class T> bool rd(std::istream& i, T& v)       { return (bool)i.read(reinterpret_cast<char*>(&v), sizeof(T)); }
    void wrStr(std::ostream& o, const std::string& s) { uint32_t n = (uint32_t)s.size(); wr(o, n); if (n) o.write(s.data(), n); }
    bool rdStr(std::istream& i, std::string& s)
    {
        uint32_t n = 0; if (!rd(i, n)) return false;
        if (n > (1u << 28)) return false;            // sanity guard
        s.resize(n); if (n) i.read(&s[0], n); return (bool)i;
    }
    void wrMat(std::ostream& o, const Material& m, uint32_t version)
    {
        wr(o, m.baseColor); wr(o, m.metallic); wr(o, m.roughness); wr(o, m.ao); wr(o, m.microOcclusion);
        wr(o, m.emissive); wrStr(o, m.diffuseTexPath);
        wrStr(o, m.normalTexPath); wrStr(o, m.ormTexPath); wrStr(o, m.emissiveTexPath);
        int32_t wm = (int32_t)m.wrapMode; wr(o, wm); wr(o, m.uvTiling);
        if (version < 5) return;
        wrStr(o, m.displacementTexPath);
        wr(o, uint8_t(m.bTessellation)); wr(o, m.displacementMagnitude); wr(o, m.displacementCenter);
        if (version >= 6) wr(o, m.specular);
    }
    bool rdMat(std::istream& i, Material& m, uint32_t version)
    {
        if (version < 3) {
            glm::vec3 ka, kd, ks, km; float ns;
            if (!rd(i, ka) || !rd(i, kd) || !rd(i, ks) || !rd(i, ns) || !rd(i, km) || !rd(i, m.emissive)) return false;
            FromPhong(m, kd, ks, ns, km);
        } else {
            if (!rd(i, m.baseColor) || !rd(i, m.metallic) || !rd(i, m.roughness) || !rd(i, m.ao) || !rd(i, m.microOcclusion) || !rd(i, m.emissive)) return false;
        }
        if (!rdStr(i, m.diffuseTexPath)) return false;
        if (version >= 3 && (!rdStr(i, m.normalTexPath) || !rdStr(i, m.ormTexPath) || !rdStr(i, m.emissiveTexPath))) return false;
        int32_t wm = 0; if (!rd(i, wm)) return false; m.wrapMode = (EWrapMode)wm;
        if (!rd(i, m.uvTiling)) return false;
        if (version >= 5) {
            uint8_t enabled = 0;
            if (!rdStr(i, m.displacementTexPath) || !rd(i, enabled) ||
                !rd(i, m.displacementMagnitude) || !rd(i, m.displacementCenter)) return false;
            m.bTessellation = enabled != 0;
            if (version >= 6 && !rd(i, m.specular)) return false;
        }
        return true;
    }

}

bool UMesh::SaveBinary(const char* path) const
{
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;

    f.write("UMSH", 4);
    const auto needsDisplacement = [](const Material& m) {
        return m.bTessellation || !m.displacementTexPath.empty() ||
               m.displacementMagnitude != 4.0f || m.displacementCenter != 0.5f;
    };
    const bool extended = materials.empty() ? needsDisplacement(material)
        : std::any_of(materials.begin(), materials.end(), needsDisplacement);
    const auto hasSpecular = [](const Material& m) { return m.specular != 0.5f; };
    const bool storeSpecular = materials.empty() ? hasSpecular(material)
        : std::any_of(materials.begin(), materials.end(), hasSpecular);
    uint32_t version = storeSpecular ? 6 : extended ? 5 : 4; wr(f, version);

    uint32_t vn = (uint32_t)vertices.size(); wr(f, vn);
    for (const Vertex& v : vertices) { wr(f, v.position); wr(f, v.normal); wr(f, v.uv); wr(f, v.tangent); }

    uint32_t in = (uint32_t)indices.size(); wr(f, in);
    for (uint32_t idx : indices) wr(f, idx);

    // Normalize to slot representation: at least one slot.
    const std::vector<Material> slots = materials.empty() ? std::vector<Material>{ material } : materials;
    uint32_t sn = (uint32_t)slots.size(); wr(f, sn);
    for (const Material& m : slots) wrMat(f, m, version);

    uint32_t tn = (uint32_t)triMaterial.size(); wr(f, tn);
    for (uint32_t t : triMaterial) wr(f, t);

    uint32_t sectionCount = static_cast<uint32_t>(sections_.size()); wr(f, sectionCount);
    for (const FMeshSection& section : sections_) {
        wr(f, section.firstIndex); wr(f, section.indexCount); wr(f, section.materialSlot);
    }

    return (bool)f;
}

UMesh* UMesh::LoadBinary(const char* path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return nullptr;

    char magic[4] = {};
    if (!f.read(magic, 4) || std::memcmp(magic, "UMSH", 4) != 0) return nullptr;
    uint32_t version = 0; if (!rd(f, version) || (version < 1 || version > 6)) return nullptr;

    UMesh* m = new UMesh();

    uint32_t vn = 0; if (!rd(f, vn) || vn > (1u << 27)) { delete m; return nullptr; }
    m->vertices.resize(vn);
    for (uint32_t i = 0; i < vn; ++i)
    { Vertex& v = m->vertices[i]; if (!rd(f, v.position) || !rd(f, v.normal) || !rd(f, v.uv) || (version >= 4 && !rd(f, v.tangent))) { delete m; return nullptr; } }

    uint32_t in = 0; if (!rd(f, in) || in > (1u << 29)) { delete m; return nullptr; }
    m->indices.resize(in);
    for (uint32_t i = 0; i < in; ++i) if (!rd(f, m->indices[i])) { delete m; return nullptr; }

    uint32_t sn = 0; if (!rd(f, sn) || sn > (1u << 20)) { delete m; return nullptr; }
    m->materials.resize(sn);
    for (uint32_t i = 0; i < sn; ++i) if (!rdMat(f, m->materials[i], version)) { delete m; return nullptr; }
    if (!m->materials.empty()) m->material = m->materials[0];

    uint32_t tn = 0; if (!rd(f, tn) || tn > (1u << 29)) { delete m; return nullptr; }
    m->triMaterial.resize(tn);
    for (uint32_t i = 0; i < tn; ++i) if (!rd(f, m->triMaterial[i])) { delete m; return nullptr; }

    if (version >= 2) {
        uint32_t count = 0;
        if (!rd(f, count) || m->indices.size() % 3 != 0 || count > m->indices.size() / 3 ||
            (!m->triMaterial.empty() && m->triMaterial.size() != m->indices.size() / 3)) { delete m; return nullptr; }
        std::vector<FMeshSection> stored(count);
        for (auto& section : stored)
            if (!rd(f, section.firstIndex) || !rd(f, section.indexCount) || !rd(f, section.materialSlot)) { delete m; return nullptr; }
        std::size_t cursor = 0;
        for (std::size_t i = 0; i < stored.size(); ++i) {
            const auto& section = stored[i];
            if (section.firstIndex != cursor || section.indexCount == 0 || section.indexCount % 3 ||
                section.indexCount > m->indices.size() - cursor || section.materialSlot >= m->materials.size() ||
                (i && stored[i-1].materialSlot >= section.materialSlot)) { delete m; return nullptr; }
            for (std::size_t j = cursor; j < cursor + section.indexCount; j += 3) {
                const std::uint32_t slot = m->triMaterial.empty() ? 0u : m->triMaterial[j / 3];
                if (slot != section.materialSlot) { delete m; return nullptr; }
            }
            cursor += section.indexCount;
        }
        if (cursor != m->indices.size() ||
            std::any_of(m->indices.begin(), m->indices.end(), [&](uint32_t i) { return i >= m->vertices.size(); })) { delete m; return nullptr; }
    }

    if (version < 4) m->GenerateTangents();
    if (!m->vertices.empty() || !m->indices.empty()) m->FinalizeGeometry();
    return m;
}
