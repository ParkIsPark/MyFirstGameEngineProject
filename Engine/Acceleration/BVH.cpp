#include "BVH.h"
#include "UMesh.h"
#include "URay.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace
{
    inline glm::vec3 triV(const UMesh& m, int tri, int k)
    {
        return m.vertices[m.indices[3 * tri + k]].position;
    }
    inline glm::vec3 triCentroid(const UMesh& m, int tri)
    {
        return (triV(m, tri, 0) + triV(m, tri, 1) + triV(m, tri, 2)) / 3.0f;
    }
}

// Moller-Trumbore in mesh-local space.
bool BVH::RayTriangle(const glm::vec3& ro, const glm::vec3& rd,
                      const glm::vec3& v0, const glm::vec3& v1, const glm::vec3& v2,
                      float& t, float& u, float& v)
{
    const glm::vec3 e1 = v1 - v0, e2 = v2 - v0;
    const glm::vec3 p = glm::cross(rd, e2);
    const float det = glm::dot(e1, p);
    if (std::fabs(det) < 1e-8f) return false;
    const float inv = 1.0f / det;
    const glm::vec3 s = ro - v0;
    u = glm::dot(s, p) * inv;            if (u < 0.0f || u > 1.0f) return false;
    const glm::vec3 q = glm::cross(s, e1);
    v = glm::dot(rd, q) * inv;           if (v < 0.0f || u + v > 1.0f) return false;
    t = glm::dot(e2, q) * inv;           return t > 1e-4f;
}

namespace
{
    // Slab test: does the ray meet the AABB within [0, tMax]? Per-axis so an
    // axis-parallel ray (direction component 0) is handled without 0*inf = NaN.
    bool rayAABB(const glm::vec3& ro, const glm::vec3& rd,
                 const glm::vec3& mn, const glm::vec3& mx, float tMin, float tMax)
    {
        float tmin = tMin, tmax = tMax;
        for (int i = 0; i < 3; ++i)
        {
            if (std::fabs(rd[i]) < 1e-9f)
            {
                if (ro[i] < mn[i] || ro[i] > mx[i]) return false;   // parallel & outside the slab
            }
            else
            {
                const float inv = 1.0f / rd[i];
                float t0 = (mn[i] - ro[i]) * inv;
                float t1 = (mx[i] - ro[i]) * inv;
                if (t0 > t1) std::swap(t0, t1);
                tmin = std::max(tmin, t0);
                tmax = std::min(tmax, t1);
                if (tmin > tmax) return false;
            }
        }
        return true;
    }
}

void BVH::Build(const UMesh& mesh, int leafSize)
{
    nodes.clear();
    triIndices.clear();
    const int nTri = mesh.triangleCount();
    if (nTri == 0) return;

    triIndices.resize(nTri);
    for (int i = 0; i < nTri; ++i) triIndices[i] = static_cast<uint32_t>(i);

    std::vector<glm::vec3> centroids(nTri);
    for (int i = 0; i < nTri; ++i) centroids[i] = triCentroid(mesh, i);

    nodes.reserve(static_cast<size_t>(nTri) * 2);
    buildRange(mesh, centroids, 0, nTri, std::max(1, leafSize));
}

int BVH::buildRange(const UMesh& mesh, const std::vector<glm::vec3>& centroids,
                    int start, int count, int leafSize)
{
    const int nodeIdx = static_cast<int>(nodes.size());
    nodes.push_back(BVHNode{});

    glm::vec3 mn(FLT_MAX), mx(-FLT_MAX);
    for (int i = 0; i < count; ++i)
    {
        const int tri = static_cast<int>(triIndices[start + i]);
        for (int k = 0; k < 3; ++k) { const glm::vec3 p = triV(mesh, tri, k); mn = glm::min(mn, p); mx = glm::max(mx, p); }
    }

    if (count <= leafSize)
    {
        nodes[nodeIdx].bbMin = mn; nodes[nodeIdx].bbMax = mx;
        nodes[nodeIdx].leftOrTriStart  = start;
        nodes[nodeIdx].rightOrTriCount = count;            // > 0 -> leaf
        return nodeIdx;
    }

    const glm::vec3 ext = mx - mn;
    const int axis = (ext.x > ext.y && ext.x > ext.z) ? 0 : (ext.y > ext.z ? 1 : 2);
    const int mid = start + count / 2;
    std::nth_element(triIndices.begin() + start, triIndices.begin() + mid,
                     triIndices.begin() + start + count,
                     [&](uint32_t a, uint32_t b) { return centroids[a][axis] < centroids[b][axis]; });

    const int leftChild  = buildRange(mesh, centroids, start, mid - start, leafSize);
    const int rightChild = buildRange(mesh, centroids, mid, start + count - mid, leafSize);

    nodes[nodeIdx].bbMin = mn; nodes[nodeIdx].bbMax = mx;
    nodes[nodeIdx].leftOrTriStart  = leftChild;
    nodes[nodeIdx].rightOrTriCount = -rightChild;          // <= 0 -> inner, right = -value
    return nodeIdx;
}

namespace
{
constexpr int BinCount = 16;

bool Finite(const glm::vec3& p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

struct Box
{
    glm::vec3 lo{FLT_MAX}, hi{-FLT_MAX};
    void Include(const glm::vec3& a, const glm::vec3& b)
    {
        if (a.x < lo.x) lo.x = a.x;
        if (a.y < lo.y) lo.y = a.y;
        if (a.z < lo.z) lo.z = a.z;
        if (b.x > hi.x) hi.x = b.x;
        if (b.y > hi.y) hi.y = b.y;
        if (b.z > hi.z) hi.z = b.z;
    }
    float Area() const
    {
        const float x = hi.x-lo.x, y = hi.y-lo.y, z = hi.z-lo.z;
        return x*y + y*z + z*x; // common factor of two cancels
    }
};

struct Bin : Box
{
    int count = 0;
    void Merge(const Bin& other)
    {
        if (!other.count) return;
        Include(other.lo, other.hi);
        count += other.count;
    }
};

struct SAHBuilder
{
    BVH& tree;
    const glm::vec3 *lo, *hi, *center;
    int maxLeaf, depthLimit;

    int Build(int start, int count, int depth)
    {
        auto* first = tree.triIndices.data() + start;
        auto* last = first + count;
        Box bounds, centers;
        for (auto* it = first; it != last; ++it)
        {
            bounds.Include(lo[*it], hi[*it]);
            centers.Include(center[*it], center[*it]);
        }
        const int node = static_cast<int>(tree.nodes.size());
        tree.nodes.push_back({bounds.lo, start, bounds.hi, count});
        if (count <= 2 || depthLimit == 0) return node;

        const auto extent = centers.hi - centers.lo;
        const float area = bounds.Area();
        float best = FLT_MAX;
        int axis = -1, split = 0;
        auto bin = [&](int a, uint32_t i) {
            const auto& p = center[i];
            const float x = a == 0 ? p.x : (a == 1 ? p.y : p.z);
            const float origin = a == 0 ? centers.lo.x : (a == 1 ? centers.lo.y : centers.lo.z);
            const float width = a == 0 ? extent.x : (a == 1 ? extent.y : extent.z);
            const float id = (x-origin)/width*BinCount;
            // Clamp before conversion, including unordered values.
            return !(id > 0) ? 0 : id >= BinCount ? BinCount-1 : int(id);
        };
        if (depth <= depthLimit && area > 0)
        {
            for (int a = 0; a < 3; ++a)
            {
                if (!(extent[a] > 0) || !std::isfinite(extent[a])) continue;
                Bin bins[BinCount];
                float suffix[BinCount];
                for (auto* it = first; it != last; ++it)
                {
                    auto& b = bins[bin(a,*it)];
                    b.Include(lo[*it],hi[*it]);
                    ++b.count;
                }
                Bin right;
                for (int i = BinCount-1; i > 0; --i)
                {
                    right.Merge(bins[i]);
                    suffix[i] = right.count ? right.Area()*right.count : 0;
                }
                Bin left;
                for (int i = 1; i < BinCount; ++i)
                {
                    if (!bins[i-1].count) continue;
                    left.Merge(bins[i-1]);
                    if (left.count == count) break;
                    const float cost = 1.f + (left.Area()*left.count + suffix[i])/area;
                    if (cost < best) { best = cost; axis = a; split = i; }
                }
            }
        }
        if (count <= maxLeaf && best >= count) return node;
        int n = count/2;
        if (axis >= 0)
            n = int(std::stable_partition(first, last, [&](uint32_t i) {
                return bin(axis,i) < split;
            }) - first);
        else
        {
            axis = extent.x >= extent.y ? 0 : 1;
            if (extent.z > extent[axis]) axis = 2;
            std::nth_element(first, first+n, last, [&](uint32_t a, uint32_t b) {
                const auto x = center[a][axis], y = center[b][axis];
                return x == y ? a < b : x < y;
            });
        }
        const int left = Build(start, n, depth+1);
        const int right = Build(start+n, count-n, depth+1);
        tree.nodes[node].leftOrTriStart = left;
        tree.nodes[node].rightOrTriCount = -right;
        return node;
    }
};
}

void BVH::BuildSAH(const glm::vec3* positions, const uint32_t* indices, int count,
                   int maxLeafSize, int sahDepthLimit)
{
    std::vector<glm::vec3> lo(count), hi(count);
    for (int i = 0; i < count; ++i)
    {
        const auto& a = positions[indices[3*i]];
        const auto& b = positions[indices[3*i+1]];
        const auto& c = positions[indices[3*i+2]];
        // min/max can hide a NaN in a later operand.
        if (!Finite(a) || !Finite(b) || !Finite(c))
        {
            lo[i] = glm::vec3(FLT_MAX);
            hi[i] = glm::vec3(-FLT_MAX);
            continue;
        }
        lo[i] = glm::min(a, glm::min(b,c));
        hi[i] = glm::max(a, glm::max(b,c));
    }
    BuildSAHFromBounds(lo.data(),hi.data(),count,maxLeafSize,sahDepthLimit);
}

void BVH::BuildSAHFromBounds(const glm::vec3* minima, const glm::vec3* maxima,
                             int count, int maxLeafSize, int sahDepthLimit)
{
    nodes.clear();
    triIndices.resize(count);
    if (!count) return;
    nodes.reserve(count);
    std::vector<glm::vec3> centers(count);
    int valid = 0;
    for (int i = 0; i < count; ++i)
    {
        const auto& a = minima[i];
        const auto& b = maxima[i];
        if (!Finite(a) || !Finite(b) || a.x>b.x || a.y>b.y || a.z>b.z) continue;
        centers[i] = a*.5f + b*.5f;
        if (Finite(centers[i])) triIndices[valid++] = i;
    }
    triIndices.resize(valid);
    if (!valid) return;
    SAHBuilder{*this, minima, maxima, centers.data(), maxLeafSize, sahDepthLimit}.Build(0,valid,1);
}

template<class VertexAt, class AcceptsTriangle>
static bool Traverse(const BVH& tree, const URay& ray, VertexAt vertex, float minT, float maxT,
                     float& outT, int& outTri, float& outU, float& outV, AcceptsTriangle acceptsTriangle)
{
    const auto& nodes = tree.nodes;
    const auto& triIndices = tree.triIndices;
    if (nodes.empty() || minT > maxT) return false;

    int stack[64];
    int sp = 0;
    stack[sp++] = 0;

    float closest = maxT;
    int   hitTri  = -1;
    float hu = 0.0f, hv = 0.0f;

    while (sp > 0)
    {
        const BVHNode& n = nodes[stack[--sp]];
        if (!rayAABB(ray.origin, ray.direction, n.bbMin, n.bbMax, minT, closest)) continue;

        if (n.rightOrTriCount > 0)                        // leaf
        {
            for (int i = 0; i < n.rightOrTriCount; ++i)
            {
                const int tri = static_cast<int>(triIndices[n.leftOrTriStart + i]);
                float t, u, v;
                if (BVH::RayTriangle(ray.origin, ray.direction, vertex(tri, 0), vertex(tri, 1), vertex(tri, 2), t, u, v)
                    && t >= minT && t <= closest && acceptsTriangle(tri))
                { closest = t; hitTri = tri; hu = u; hv = v; }
            }
        }
        else if (sp + 2 <= 64)                            // inner
        {
            stack[sp++] = n.leftOrTriStart;
            stack[sp++] = -n.rightOrTriCount;
        }
    }

    if (hitTri < 0) return false;
    outT = closest; outTri = hitTri; outU = hu; outV = hv;
    return true;
}

bool BVH::Intersect(const URay& ray, const UMesh& mesh,
                    float& outT, int& outTri, float& outU, float& outV) const
{
    return IntersectInRange(ray, mesh, 0.f, FLT_MAX, outT,outTri,outU,outV);
}

bool BVH::IntersectInRange(const URay& ray, const UMesh& mesh, float minT, float maxT,
                           float& outT, int& outTri, float& outU, float& outV,
                           const std::function<bool(int)>& acceptsTriangle) const
{
    return Traverse(*this, ray, [&](int t, int k){ return triV(mesh,t,k); }, minT, maxT, outT, outTri, outU, outV,
                    [&](int tri) { return !acceptsTriangle || acceptsTriangle(tri); });
}

bool BVH::Intersect(const URay& ray, const glm::vec3* positions, const uint32_t* indices,
                    float& outT, int& outTri, float& outU, float& outV) const
{
    return Traverse(*this, ray, [&](int t, int k){ return positions[indices[3*t+k]]; }, 0.f, FLT_MAX,
                    outT, outTri, outU, outV, [](int) { return true; });
}

int BVH::Depth() const
{
    if (nodes.empty()) return 0;
    // iterative depth via (node, depth) stack
    int maxD = 0;
    std::vector<std::pair<int,int>> st{ { 0, 1 } };
    while (!st.empty())
    {
        auto [ni, d] = st.back(); st.pop_back();
        maxD = std::max(maxD, d);
        const BVHNode& n = nodes[ni];
        if (n.rightOrTriCount <= 0)
        {
            st.push_back({ n.leftOrTriStart,    d + 1 });
            st.push_back({ -n.rightOrTriCount,  d + 1 });
        }
    }
    return maxD;
}
