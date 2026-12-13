#include "FDisplacementBake.h"
#include "FRenderScene.h"
#include "FTextureSamplingPolicy.h"
#include "UMesh.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <tuple>

namespace
{
using Slot = FDisplacementBakeKey::FSlot;

std::uint32_t TriangleSlot(const FRenderMeshInstance& instance, int t)
{
    return instance.triangleMaterialSlots && size_t(t) < instance.triangleMaterialSlotCount
        ? (*instance.triangleMaterialSlots)[t] : 0;
}

Slot ResolveSlot(const FResolvedRenderMaterial& m, glm::vec2 tiling)
{
    if (!m.bTessellation || !m.source || !m.displacementMagnitude) return {};
    const auto& p = m.source->displacementPixels;
    if (p.width <= 0 || p.height <= 0 || p.channels < 1 || p.channels > 4 ||
        p.data.size() / p.channels / p.height < size_t(p.width)) return {};
    return {&p, m.source->RuntimeRevision(), p.width, p.height,
        m.displacementMagnitude, m.displacementCenter,
        m.source->wrapMode == EWrapMode::Repeat, tiling * m.source->uvTiling};
}

float Texels(const Slot& slot, glm::vec2 delta)
{
    return glm::length(delta * slot.tiling * glm::vec2(slot.width,slot.height));
}

void Measure(const FRenderMeshInstance& instance, FDisplacementBake::FRecipe& recipe)
{
    const auto& mesh = *instance.mesh;
    recipe.revision = mesh.GeometryRevision();
    recipe.displaced = recipe.plain = 0;
    float longest = 1;
    for (int t = 0; t < mesh.triangleCount(); ++t)
    {
        auto index = TriangleSlot(instance, t);
        const auto& slots = recipe.key.slots;
        const auto& slot = slots[index < slots.size() ? index : 0];
        if (!slot.pixels) { ++recipe.plain; continue; }
        ++recipe.displaced;
        const auto* v = mesh.indices.data()+3*t;
        for (int i = 0; i < 3; ++i)
            longest = std::max(longest, Texels(slot,
                mesh.vertices[v[i]].uv - mesh.vertices[v[(i+1)%3]].uv));
    }
    recipe.wanted = int(std::ceil(std::min(64.f, longest)));
}
}

bool Slot::operator==(const Slot& s) const
{
    return pixels == s.pixels && contentRevision == s.contentRevision &&
        width == s.width && height == s.height && repeat == s.repeat &&
        !std::memcmp(&magnitude,&s.magnitude,sizeof(float)) &&
        !std::memcmp(&center,&s.center,sizeof(float)) &&
        !std::memcmp(&tiling,&s.tiling,sizeof(tiling));
}

bool FDisplacementBakeKey::Matches(const FDisplacementBakeKey& other) const
{
    if (slots != other.slots) return false;
    const float tolerance = 1e-4f * std::max({metric[0][0],metric[1][1],metric[2][2]});
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (std::abs(metric[i][j]-other.metric[i][j]) > tolerance) return false;
    return true;
}

void FDisplacementBake::FHeightMap::Refresh(const FMaterialTexturePixels& p, std::uint64_t revision)
{
    used = true;
    if (!levels.empty() && checkedRevision == revision) return;
    checkedRevision = revision;
    // RuntimeRevision includes shading-only edits. Compare the exact sampled
    // red channel once on dirtiness, reusing mip zero as the comparison copy.
    if (!levels.empty() && levels.front().width == p.width && levels.front().height == p.height)
    {
        const auto& red = levels.front().red;
        size_t i = 0;
        while (i < red.size() && red[i] == p.data[i*p.channels]) ++i;
        if (i == red.size()) return;
    }
    levels = MakePyramid(p);
    contentRevision = revision;
}

void FDisplacementBake::Begin()
{
    current_.clear();
    remaining_ = Total;
    for (auto& r : recipes_) r.used = false;
}

const FDisplacementBake::FRecipe* FDisplacementBake::Resolve(const FRenderMeshInstance& instance)
{
    FDisplacementBakeKey key;
    if (instance.materialOverride)
        key.slots.push_back(ResolveSlot(*instance.materialOverride, instance.uvTiling));
    else
        for (const auto& m : instance.materialSlots)
            key.slots.push_back(ResolveSlot(m, instance.uvTiling));
    if (std::none_of(key.slots.begin(), key.slots.end(), [](const Slot& s){return s.pixels;}))
        return nullptr;
    const glm::mat3 linear(instance.modelTransform);
    key.metric = glm::transpose(linear)*linear;
    const float determinant = glm::determinant(key.metric);
    if (!(determinant > 1e-12f) || !std::isfinite(determinant)) return nullptr;

    // Material identities assigned during extraction also shift. Each
    // displacementPixels member has the lifetime of its source material.
    const auto component = instance.componentIdentity ? instance.componentIdentity : instance.owner;
    PreviewKey identity{component,{}};
    for (auto& slot : key.slots)
    {
        if (component) identity.second.push_back(reinterpret_cast<std::uintptr_t>(slot.pixels));
        if (!slot.pixels) continue;
        auto& map = maps_[slot.pixels];
        map.Refresh(*slot.pixels,slot.contentRevision);
        slot.contentRevision = map.contentRevision;
    }
    const auto asset = instance.mesh->AssetId();
    const auto prev = previous_.find(identity);
    const auto matches = [&](const FRecipe& r){ return r.asset == asset && r.key.Matches(key); };
    // A full resident bake also serves an instance being edited to that key.
    auto it = std::find_if(recipes_.begin(),recipes_.end(),
        [&](const FRecipe& r){ return !r.preview && matches(r); });
    const bool preview = it == recipes_.end() && prev != previous_.end() && !matches(recipes_[prev->second]);
    if (preview)
        it = std::find_if(recipes_.begin(),recipes_.end(),
            [&](const FRecipe& r){ return r.preview && matches(r); });
    if (it == recipes_.end())
    {
        recipes_.emplace_back();
        it = recipes_.end()-1;
        it->asset = asset;
        it->key = std::move(key);
        it->preview = preview;
    }
    if (!it->used)
    {
        const bool revisionChanged = it->revision != instance.mesh->GeometryRevision();
        if (!it->id || revisionChanged)
            Measure(instance,*it);
        const int budget = std::min(remaining_,PerMesh);
        int level = preview ? 1 : it->wanted;
        while (level > 1 && it->plain + 1LL*it->displaced*level*level > budget) --level;
        if (!it->id || (it->level != level && !revisionChanged))
            it->id = nextId_++;
        it->level = level;
        if (level > 1) remaining_ -= it->Count();
        it->used = true;
    }
    if (component) current_[std::move(identity)] = it->id;
    return &*it;
}

void FDisplacementBake::End()
{
    recipes_.erase(std::remove_if(recipes_.begin(),recipes_.end(),
        [](const FRecipe& r){ return !r.used; }),recipes_.end());
    std::unordered_map<std::uint32_t,std::uint32_t> index;
    for (size_t i = 0; i < recipes_.size(); ++i) index[recipes_[i].id] = i;
    previous_.clear();
    for (const auto& item : current_) previous_[item.first] = index.at(item.second);
    for (auto it = maps_.begin(); it != maps_.end();)
    {
        if (!it->second.used) it = maps_.erase(it);
        else { it->second.used = false; ++it; }
    }
}

// ResolveAdditionalTexture uses a clamp-to-edge sampler after TES addressing.
float FDisplacementBake::FMip::Sample(glm::vec2 uv) const
{
    const float x = uv.x*width-.5f, y = uv.y*height-.5f;
    const int a = int(std::floor(x)), b = int(std::floor(y));
    const auto texel = [&](int i, int j) {
        return float(red[std::clamp(j,0,height-1)*width + std::clamp(i,0,width-1)]);
    };
    return glm::mix(glm::mix(texel(a,b),texel(a+1,b),x-a),
                    glm::mix(texel(a,b+1),texel(a+1,b+1),x-a),y-b);
}

FDisplacementBake::Pyramid FDisplacementBake::MakePyramid(const FMaterialTexturePixels& p)
{
    Material source;
    source.texWidth = p.width;
    source.texHeight = p.height;
    source.texChannels = p.channels;
    source.texData = p.data;
    const auto rgba = ResampleRGBA8ToLayer(source,p.width,p.height);
    Pyramid levels;
    levels.push_back({p.width,p.height,{}});
    auto& red = levels.front().red;
    red.reserve(rgba.size()/4);
    for (size_t i = 0; i < rgba.size(); i += 4) red.push_back(rgba[i]);
    while (levels.back().width > 1 || levels.back().height > 1)
    {
        const auto& prev = levels.back();
        FMip next{std::max(1,prev.width/2),std::max(1,prev.height/2),{}};
        next.red.reserve(next.width*next.height);
        for (int y = 0; y < next.height; ++y)
            for (int x = 0; x < next.width; ++x)
                next.red.push_back(static_cast<unsigned char>(std::round(
                    prev.Sample({(x+.5f)/next.width,(y+.5f)/next.height}))));
        levels.push_back(std::move(next));
    }
    return levels;
}

FBakedGeometry FDisplacementBake::Bake(const FRenderMeshInstance& instance, const FRecipe& recipe)
{
    const auto& mesh = *instance.mesh;
    const auto& slots = recipe.key.slots;
    std::vector<FPatchVertex> points;
    std::vector<uint32_t> elements;
    mesh.BuildPatchGeometry(points,elements);
    const auto inverseMetric = glm::inverse(recipe.key.metric);
    const int n = recipe.level;
    FBakedGeometry out;
    out.indices.reserve(3*recipe.Count());
    out.slots.reserve(recipe.Count());
    out.vertices.reserve(recipe.displaced*(n+1)*(n+2)/2 + recipe.plain*3);
    // Weld positions only. Shading attributes remain local to each UV chart.
    using Boundary = std::tuple<uint32_t,uint32_t,uint32_t,int>;
    std::map<Boundary,glm::vec3> boundary;
    std::vector<uint32_t> canonical;
    for (const auto& slot : slots)
        canonical.push_back(static_cast<uint32_t>(std::find(slots.begin(),slots.end(),slot)-slots.begin()));
    const Slot* first = nullptr;
    for (int t = 0; t < mesh.triangleCount(); ++t)
    {
        const uint32_t parent = TriangleSlot(instance,t);
        uint32_t index = parent < slots.size() ? parent : 0;
        const auto& slot = slots[index];
        const uint32_t start = static_cast<uint32_t>(out.vertices.size());
        auto emit = [&](uint32_t a, uint32_t b, uint32_t c) {
            out.indices.push_back(a);
            out.indices.push_back(b);
            out.indices.push_back(c);
            out.slots.push_back(parent);
        };
        if (!slot.pixels)
        {
            out.uniform = false;
            for (int k = 0; k < 3; ++k)
                out.vertices.push_back(mesh.vertices[mesh.indices[3*t+k]]);
            emit(start,start+1,start+2);
            continue;
        }
        if (!first) first = &slot;
        if (!(slot == *first)) out.uniform = false;
        index = canonical[index];
        const auto& levels = maps_.at(slot.pixels).levels;
        auto height = [&](glm::vec2 uv, float lod) {
            uv *= slot.tiling;
            uv = slot.repeat ? glm::fract(uv) : glm::clamp(uv,0.f,1.f);
            lod = std::min(lod,float(levels.size()-1));
            const int lo = int(lod);
            const float v = levels[lo].Sample(uv);
            return (lod == lo ? v : glm::mix(v,levels[lo+1].Sample(uv),lod-lo))/255.f;
        };
        Vertex cp[3];
        uint32_t ids[3];
        glm::vec4 chart[3];
        float edgeMip[3], faceMip = 0;
        for (int e = 0; e < 3; ++e)
        {
            cp[e] = points[elements[3*t+e]].vertex;
            ids[e] = mesh.WeldedPositionId(mesh.indices[3*t+e]);
        }
        auto mip = [&](glm::vec2 delta){ return std::log2(std::max(1.f,Texels(slot,delta)/n)); };
        for (int e = 0; e < 3; ++e)
        {
            const auto& p = points[elements[3*t+e]];
            auto u = cp[(e+1)%3].uv, v = cp[(e+2)%3].uv;
            chart[e] = p.overrideEdge ? p.edgeUV : glm::vec4(u,v);
            const auto& c = chart[e];
            edgeMip[e] = mip({c.x-c.z,c.y-c.w});
            faceMip = std::max(faceMip,mip(u-v));
        }
        auto vertex = [&](int i, int j) {
            const int k[3] = {n-i-j,i,j};
            const glm::vec3 w = glm::vec3(k[0],k[1],k[2])/float(n);
            auto blend = [&](auto field) {
                return w.x*(cp[0].*field) + w.y*(cp[1].*field) + w.z*(cp[2].*field);
            };
            auto normal = blend(&Vertex::normal);
            normal /= std::sqrt(std::max(1e-20f,glm::dot(normal,normal)));
            Vertex v(blend(&Vertex::position),normal,blend(&Vertex::uv),blend(&Vertex::tangent));
            auto direction = blend(&Vertex::displacementNormal);
            auto uv = v.uv;
            float lod = faceMip;
            glm::vec3* shared = nullptr;
            if (!k[0] || !k[1] || !k[2])
            {
                const int corner = k[0]==n ? 0 : k[1]==n ? 1 : k[2]==n ? 2 : -1;
                const int e = !k[0] ? 0 : !k[1] ? 1 : 2;
                int a = (e+1)%3, b = (e+2)%3;
                if (ids[a] > ids[b]) std::swap(a,b);
                if (corner >= 0) a = b = corner;
                auto entry = boundary.try_emplace({index,ids[a],ids[b],corner >= 0 ? 0 : k[b]});
                shared = &entry.first->second;
                if (!entry.second) { v.position = *shared; return v; }
                if (corner >= 0)
                {
                    uv = cp[corner].displacementUV;
                    lod = 0;
                }
                else
                {
                    const auto& c = chart[e];
                    const bool forward = a == (e+1)%3;
                    const glm::vec2 left(c.x,c.y), right(c.z,c.w);
                    uv = w[a]*(forward ? left : right) + w[b]*(forward ? right : left);
                    lod = edgeMip[e];
                }
            }
            // L^-1 normalize(L^-T n) with G = transpose(L)*L.
            const auto offset = inverseMetric*direction;
            const float norm = std::sqrt(std::max(1e-20f,glm::dot(direction,offset)));
            v.position += offset*((height(uv,lod)-slot.center)*slot.magnitude/norm);
            if (shared) *shared = v.position;
            return v;
        };
        uint32_t row = start;
        for (int i = 0; i <= n; ++i)
        {
            const auto next = row + n-i+1;
            for (int j = 0; j <= n-i; ++j)
            {
                out.vertices.push_back(vertex(i,j));
                if (j < n-i) emit(row+j,next+j,row+j+1);
                if (j+1 < n-i) emit(next+j,next+j+1,row+j+1);
            }
            row = next;
        }
    }
    return out;
}
