#include "FRaySceneCache.h"

#include "BVH.h"
#include "FRenderScene.h"
#include "FRenderMath.h"
#include "FTextureSamplingPolicy.h"
#include "UMesh.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <set>
#include <cstring>
#include <filesystem>
#include <limits>
#include <unordered_set>

namespace
{
using Clock = std::chrono::steady_clock;
std::uint64_t Elapsed(Clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
}

constexpr int GLTexelsPerTriangle = 7;
constexpr int VulkanTexelsPerTriangle = 10;
constexpr std::uint64_t ExactFloatIntegerLimit = 16777216ull;
constexpr std::size_t MaxPackedMaterialAtlasBytes = 256u * 1024u * 1024u;

void HashBytes(std::uint64_t& hash, const void* bytes, std::size_t count)
{
    const auto* data = static_cast<const unsigned char*>(bytes);
    for (std::size_t i = 0; i < count; ++i)
    {
        hash ^= data[i];
        hash *= 1099511628211ull;
    }
}

float EncodeUInt(std::uint32_t value)
{
    float encoded = 0.0f;
    static_assert(sizeof(encoded) == sizeof(value), "uint bits must fit a float texel");
    std::memcpy(&encoded, &value, sizeof(value));
    return encoded;
}

const FResolvedRenderMaterial& MaterialAt(const FRenderMeshInstance& instance,
                                          std::size_t index)
{
    static const FResolvedRenderMaterial fallback;
    if (instance.materialOverride) return *instance.materialOverride;
    if (instance.materialSlots.empty()) return fallback;
    return instance.materialSlots[index < instance.materialSlots.size() ? index : 0u];
}

std::size_t MaterialCount(const FRenderMeshInstance& instance)
{
    return instance.materialOverride ? 1u : std::max<std::size_t>(1u,
        instance.materialSlots.size());
}

std::uint32_t MaterialIdentityAt(const FRenderMeshInstance& instance,
                                 std::size_t index)
{
    if (instance.materialOverride) return instance.materialOverrideIdentity;
    return index < instance.materialSlotIdentities.size()
        ? instance.materialSlotIdentities[index] : 0u;
}

bool HasCPUTexture(const FResolvedRenderMaterial& material)
{
    if (!material.source) return false;
    const Material& source = *material.source;
    const int channels = source.texChannels > 0 ? source.texChannels : 3;
    if (source.texWidth <= 0 || source.texHeight <= 0 || channels < 1 || channels > 4)
        return false;
    const std::size_t required = static_cast<std::size_t>(source.texWidth) *
        static_cast<std::size_t>(source.texHeight) * static_cast<std::size_t>(channels);
    return source.texData.size() >= required;
}

void HashMaterial(std::uint64_t& hash, const FResolvedRenderMaterial& material,
                  std::uint32_t identity, const glm::vec2& instanceTiling,
                  std::unordered_set<const Material*>& evaluatedSources,
                  FRaySceneCacheStats& stats)
{
    HashBytes(hash, &identity, sizeof(identity));
    HashBytes(hash, &material.bTessellation, sizeof(material.bTessellation));
    HashBytes(hash, &material.displacementMagnitude, sizeof(material.displacementMagnitude));
    HashBytes(hash, &material.displacementCenter, sizeof(material.displacementCenter));
    HashBytes(hash, &material.baseColor, sizeof(material.baseColor));
    HashBytes(hash, &material.metallic, sizeof(material.metallic));
    HashBytes(hash, &material.specular, sizeof(material.specular));
    HashBytes(hash, &material.roughness, sizeof(material.roughness));
    HashBytes(hash, &material.ao, sizeof(material.ao));
    HashBytes(hash, &material.microOcclusion, sizeof(material.microOcclusion));
    HashBytes(hash, &material.emissive, sizeof(material.emissive));
    HashBytes(hash, &material.blendMode, sizeof(material.blendMode));
    HashBytes(hash, &material.rayTracedGlass, sizeof(material.rayTracedGlass));
    HashBytes(hash, &material.opacity, sizeof(material.opacity));
    HashBytes(hash, &material.refraction, sizeof(material.refraction));
    HashBytes(hash, &material.transmittanceColor, sizeof(material.transmittanceColor));
    HashBytes(hash, &material.transmittanceDistance, sizeof(material.transmittanceDistance));
    HashBytes(hash, &material.castRayTracedShadows,
              sizeof(material.castRayTracedShadows));
    HashBytes(hash, &material.runtimeRevision, sizeof(material.runtimeRevision));
    HashBytes(hash, &instanceTiling, sizeof(instanceTiling));
    const std::size_t pathLength = material.diffuseTexturePath.size();
    HashBytes(hash, &pathLength, sizeof(pathLength));
    if (pathLength)
        HashBytes(hash, material.diffuseTexturePath.data(), pathLength);
    if (!material.source) return;
    const Material& source = *material.source;
    if (!evaluatedSources.insert(&source).second) return;
    ++stats.materialTextureMetadataEvaluations;
    const std::uint64_t sourceRuntimeRevision = source.RuntimeRevision();
    HashBytes(hash, &sourceRuntimeRevision, sizeof(sourceRuntimeRevision));
    HashBytes(hash, &source.texture, sizeof(source.texture));
    HashBytes(hash, &source.texWidth, sizeof(source.texWidth));
    HashBytes(hash, &source.texHeight, sizeof(source.texHeight));
    HashBytes(hash, &source.texChannels, sizeof(source.texChannels));
    HashBytes(hash, &source.wrapMode, sizeof(source.wrapMode));
    HashBytes(hash, &source.uvTiling, sizeof(source.uvTiling));
    const std::size_t bytes = source.texData.size();
    HashBytes(hash, &bytes, sizeof(bytes));
    std::error_code stampError;
    const auto stamp = std::filesystem::last_write_time(
        material.diffuseTexturePath, stampError);
    const auto stampValue = stampError ? std::filesystem::file_time_type::duration::rep{} :
        stamp.time_since_epoch().count();
    HashBytes(hash, &stampValue, sizeof(stampValue));
}
} // namespace

const FPackedRayScene& FRaySceneCache::Prepare(const FRenderScene& scene, bool bakeDisplacement, bool bruteForce)
{
    if (bruteForce_ != bruteForce)
    {
        Clear();
        bruteForce_ = bruteForce;
    }
    packed_.valid = true;
    packed_.diagnostic.clear();
    packed_.warnings.clear();
    std::unordered_set<std::uint64_t> rejected;
    std::unordered_set<std::uint64_t> validated;
    for (const FRenderMeshInstance& instance : scene.meshes)
    {
        if (!instance.mesh || !validated.insert(instance.mesh->AssetId()).second) continue;
        const UMesh& mesh = *instance.mesh;
        if (mesh.vertices.empty())
        {
            packed_.valid = false;
            packed_.diagnostic = "Ray mesh " + std::to_string(mesh.AssetId()) +
                " has no vertices";
            return packed_;
        }
        if (mesh.indices.empty())
        {
            packed_.valid = false;
            packed_.diagnostic = "Ray mesh " + std::to_string(mesh.AssetId()) +
                " has no triangle indices";
            return packed_;
        }
        if (mesh.indices.size() % 3u != 0u)
        {
            packed_.valid = false;
            packed_.diagnostic = "Ray mesh " + std::to_string(mesh.AssetId()) +
                " index count is not a multiple of three";
            return packed_;
        }
        if (mesh.indices.size() / 3u > ExactFloatIntegerLimit)
        {
            packed_.valid = false;
            packed_.diagnostic = "Ray mesh " + std::to_string(mesh.AssetId()) +
                " exceeds the exact 24-bit GL33 traversal-index range";
            return packed_;
        }
        // Check source geometry before displacement can consume a NaN. Cache
        // the verdict by revision just like the BLAS, including failed meshes.
        auto& checked = geometryChecks_[mesh.AssetId()];
        if(mesh.IsInteractiveEditing()) continue; // Existing ray geometry is held until release.
        if (!checked.initialized || checked.revision != mesh.GeometryRevision()) {
            bool finite = true;
            for (std::uint32_t index : mesh.indices)
            {
                if (index >= mesh.vertices.size())
                {
                    packed_.valid = false;
                    packed_.diagnostic = "Ray mesh " + std::to_string(mesh.AssetId()) +
                        " contains an out of bounds vertex index";
                    return packed_;
                }
                const auto& position = mesh.vertices[index].position;
                finite &= std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
            }
            checked = {mesh.GeometryRevision(), true, finite};
        }
        if (!checked.finite) {
            rejected.insert(mesh.AssetId());
            packed_.warnings.push_back("Skipping ray mesh " + std::to_string(mesh.AssetId()) +
                                       " with non-finite triangles");
        }
    }
    if (scene.meshes.size() > ExactFloatIntegerLimit)
    {
        packed_.valid = false;
        packed_.diagnostic =
            "Ray scene exceeds the exact 24-bit GL33 instance-index range";
        return packed_;
    }
    for (auto it = geometryChecks_.begin(); it != geometryChecks_.end();)
        if (!validated.count(it->first)) it = geometryChecks_.erase(it); else ++it;
    bakes_.Begin();
    std::set<FBLASKey> used, failedThisFrame;
    std::vector<FBLASKey> orderedAssets, instanceKeys;
    std::unordered_set<std::uintptr_t> seenComponents;
    std::unordered_set<std::uint64_t> reduced;
    std::vector<const FRenderMeshInstance*> validInstances;
    validInstances.reserve(scene.meshes.size());
    bool rebuilt = false;
    for (const FRenderMeshInstance& instance : scene.meshes)
    {
        if (!instance.mesh || instance.mesh->triangleCount() <= 0) continue;
        // Neither the local ray nor the displacement metric has an inverse
        // for a collapsed instance. Omit it from both packing and the TLAS.
        const float det = glm::determinant(glm::mat3(instance.modelTransform));
        if (!std::isfinite(det) || det == 0.f) continue;
        const std::uint64_t asset = instance.mesh->AssetId();
        if (rejected.count(asset)) continue;
        const auto component=instance.componentIdentity ? instance.componentIdentity : instance.owner;
        if(component) seenComponents.insert(component);
        if(instance.mesh->IsInteractiveEditing()) {
            const auto held=interactiveKeys_.find(component);
            if(held==interactiveKeys_.end() || held->second.asset!=asset || blas_.find(held->second)==blas_.end()) continue;
            validInstances.push_back(&instance); instanceKeys.push_back(held->second);
            if(used.insert(held->second).second) { orderedAssets.push_back(held->second); ++stats_.blasReuses; }
            continue;
        }
        const auto bakeStart = Clock::now();
        const auto* recipe = bakeDisplacement && backend_ == ERHIBackend::Vulkan
            ? bakes_.Resolve(instance) : nullptr;
        const FBLASKey key{asset, recipe ? recipe->id : 0};
        if(component) interactiveKeys_[component]=key;
        // One bad displacement recipe must not hide valid instances sharing
        // the asset. Retry only after a key or geometry revision change.
        const auto skipBake = [&] {
            if (failedThisFrame.insert(key).second)
                packed_.warnings.push_back("Skipping non-finite ray bake for mesh " + std::to_string(asset));
        };
        const auto failure = failedBakes_.find(key);
        if (failure != failedBakes_.end() && failure->second == instance.mesh->GeometryRevision()) {
            skipBake();
            continue;
        }
        validInstances.push_back(&instance);
        instanceKeys.push_back(key);
        if (!used.insert(key).second) continue;
        orderedAssets.push_back(key);
        const bool capped = recipe && !recipe->preview && recipe->level < recipe->wanted;
        if (capped && reduced.insert(asset).second)
            packed_.warnings.push_back("Displaced mesh " + std::to_string(asset) +
                " baked at level " + std::to_string(recipe->level) + " instead of " +
                std::to_string(recipe->wanted) + " (ray memory cap)");
        auto found = blas_.find(key);
        if (found != blas_.end() && found->second.revision == instance.mesh->GeometryRevision())
        {
            ++stats_.blasReuses;
            continue;
        }
        FBakedGeometry baked;
        if (recipe)
        {
            baked = bakes_.Bake(instance,*recipe);
            stats_.displacementBakeMicroseconds += Elapsed(bakeStart);
            if (recipe->preview) ++stats_.displacementBakePreviews;
            else ++stats_.displacementBakes;
            if (capped) ++stats_.displacementBakeReductions;
        }
        const auto buildStart = Clock::now();
        const auto& vertices = recipe ? baked.vertices : instance.mesh->vertices;
        const auto& indices = recipe ? baked.indices : instance.mesh->indices;
        const int count = static_cast<int>(indices.size()/3);
        FBLAS built;
        built.revision = instance.mesh->GeometryRevision();
        built.closed = baked.uniform && IsClosedTriangleMesh(*instance.mesh);
        BVH bvh;
        std::vector<glm::vec3> positions;
        positions.reserve(vertices.size());
        for (const auto& v : vertices) positions.push_back(v.position);
        bvh.BuildSAH(positions.data(), indices.data(), count, 4, bruteForce ? 0 : 32);
        stats_.blasBuildMicroseconds += Elapsed(buildStart);
        if (bvh.triIndices.size() != size_t(count))
        {
            // A bake can also overflow even when its source positions are finite.
            failedBakes_[key] = built.revision;
            skipBake();
            validInstances.pop_back();
            instanceKeys.pop_back();
            orderedAssets.pop_back();
            used.erase(key);
            continue;
        }
        if (bvh.nodes.size() > ExactFloatIntegerLimit ||
            bvh.triIndices.size() > ExactFloatIntegerLimit)
        {
            packed_.valid = false;
            packed_.diagnostic = "Ray mesh " + std::to_string(asset) +
                " exceeds the exact 24-bit GL33 BVH-index range";
            return packed_;
        }
        built.depth = bvh.Depth();
        built.nodeTexels.reserve(bvh.nodes.size() * 2);
        for (const BVHNode& node : bvh.nodes)
        {
            if (std::abs(static_cast<long long>(node.leftOrTriStart)) >
                    static_cast<long long>(ExactFloatIntegerLimit) ||
                std::abs(static_cast<long long>(node.rightOrTriCount)) >
                    static_cast<long long>(ExactFloatIntegerLimit))
            {
                packed_.valid = false;
                packed_.diagnostic = "Ray mesh " + std::to_string(asset) +
                    " contains a BVH field outside the exact 24-bit GL33 range";
                return packed_;
            }
            built.nodeTexels.emplace_back(node.bbMin,
                static_cast<float>(node.leftOrTriStart));
            built.nodeTexels.emplace_back(node.bbMax,
                static_cast<float>(node.rightOrTriCount));
        }
        built.triangleIndices.reserve(bvh.triIndices.size());
        for (std::uint32_t triangleIndex : bvh.triIndices)
            built.triangleIndices.push_back(static_cast<float>(triangleIndex));
        built.triangleTexels.reserve(static_cast<std::size_t>(
            count) * (backend_ == ERHIBackend::Vulkan ? VulkanTexelsPerTriangle : GLTexelsPerTriangle));
        for (int triangle = 0; triangle < count; ++triangle)
        {
            const Vertex& a = vertices[indices[3 * triangle]];
            const Vertex& b = vertices[indices[3 * triangle + 1]];
            const Vertex& c = vertices[indices[3 * triangle + 2]];
            built.triangleTexels.emplace_back(a.position, a.uv.x);
            built.triangleTexels.emplace_back(b.position, b.uv.x);
            built.triangleTexels.emplace_back(c.position, c.uv.x);
            built.triangleTexels.emplace_back(a.normal, a.uv.y);
            built.triangleTexels.emplace_back(b.normal, b.uv.y);
            built.triangleTexels.emplace_back(c.normal, c.uv.y);
            const auto slot = recipe ? baked.slots[triangle] :
                (instance.triangleMaterialSlots && size_t(triangle) < instance.triangleMaterialSlotCount
                    ? (*instance.triangleMaterialSlots)[triangle] : 0u);
            built.triangleTexels.emplace_back(EncodeUInt(slot), 0.0f, 0.0f, 0.0f);
            if (backend_ == ERHIBackend::Vulkan) {
                built.triangleTexels.push_back(a.tangent);
                built.triangleTexels.push_back(b.tangent);
                built.triangleTexels.push_back(c.tangent);
            }
        }
        built.minimum = bvh.nodes.front().bbMin;
        built.maximum = bvh.nodes.front().bbMax;
        if (found == blas_.end())
        {
            blas_.emplace(key, std::move(built));
            ++stats_.blasBuilds;
        }
        else
        {
            found->second = std::move(built);
            ++stats_.blasRebuilds;
        }
        rebuilt = true;
    }

    bakes_.End();
    for(auto it=interactiveKeys_.begin();it!=interactiveKeys_.end();)
        if(!seenComponents.count(it->first)) it=interactiveKeys_.erase(it); else ++it;
    for (auto it = failedBakes_.begin(); it != failedBakes_.end();)
        if (!failedThisFrame.count(it->first)) it = failedBakes_.erase(it); else ++it;
    for (auto it = blas_.begin(); it != blas_.end();)
    {
        if (!used.count(it->first))
        {
            it = blas_.erase(it);
            ++stats_.blasReleases;
            rebuilt = true;
        }
        else ++it;
    }
    stats_.residentBLAS = blas_.size();

    std::uint64_t setHash = 1469598103934665603ull;
    stats_.residentBakedTriangles = 0;
    for (const auto asset : orderedAssets)
    {
        HashBytes(setHash, &asset.asset, sizeof(asset.asset));
        HashBytes(setHash, &asset.bake, sizeof(asset.bake));
        if (asset.bake) stats_.residentBakedTriangles += blas_.at(asset).triangleIndices.size();
        const std::uint64_t revision = blas_.at(asset).revision;
        HashBytes(setHash, &revision, sizeof(revision));
    }
    packed_.blasChanged = rebuilt || setHash != blasSetHash_;
    packed_.maximumBLASDepth = 0;
    for (const auto asset : orderedAssets)
        packed_.maximumBLASDepth = std::max(
            packed_.maximumBLASDepth, blas_.at(asset).depth);

    struct FOffset { int node = 0; int triangle = 0; int index = 0; };
    std::map<FBLASKey, FOffset> offsets;
    if (packed_.blasChanged)
    {
        packed_.triangleTexels.clear();
        packed_.blasNodeTexels.clear();
        packed_.blasTriangleIndices.clear();
        for (const auto asset : orderedAssets)
        {
            const FBLAS& blas = blas_.at(asset);
            if (packed_.blasNodeTexels.size() / 2u > ExactFloatIntegerLimit ||
                packed_.triangleTexels.size() / (backend_ == ERHIBackend::Vulkan ? VulkanTexelsPerTriangle : GLTexelsPerTriangle) >
                    ExactFloatIntegerLimit ||
                packed_.blasTriangleIndices.size() > ExactFloatIntegerLimit)
            {
                packed_.valid = false;
                packed_.diagnostic =
                    "Packed ray BLAS offsets exceed the exact 24-bit GL33 range";
                return packed_;
            }
            offsets[asset] = {
                static_cast<int>(packed_.blasNodeTexels.size() / 2),
                static_cast<int>(packed_.triangleTexels.size() / (backend_ == ERHIBackend::Vulkan ? VulkanTexelsPerTriangle : GLTexelsPerTriangle)),
                static_cast<int>(packed_.blasTriangleIndices.size()),
            };
            packed_.triangleTexels.insert(packed_.triangleTexels.end(),
                blas.triangleTexels.begin(), blas.triangleTexels.end());
            packed_.blasNodeTexels.insert(packed_.blasNodeTexels.end(),
                blas.nodeTexels.begin(), blas.nodeTexels.end());
            packed_.blasTriangleIndices.insert(packed_.blasTriangleIndices.end(),
                blas.triangleIndices.begin(), blas.triangleIndices.end());
        }
        packed_.triangleCount = static_cast<int>(
            packed_.triangleTexels.size() / (backend_ == ERHIBackend::Vulkan ? VulkanTexelsPerTriangle : GLTexelsPerTriangle));
        packed_.blasRevision = nextBLASRevision_++;
        blasSetHash_ = setHash;
    }
    else
    {
        int node = 0, triangle = 0, index = 0;
        for (const auto asset : orderedAssets)
        {
            const FBLAS& blas = blas_.at(asset);
            offsets[asset] = {node, triangle, index};
            node += static_cast<int>(blas.nodeTexels.size() / 2);
            triangle += static_cast<int>(blas.triangleTexels.size() / (backend_ == ERHIBackend::Vulkan ? VulkanTexelsPerTriangle : GLTexelsPerTriangle));
            index += static_cast<int>(blas.triangleIndices.size());
        }
    }

    stats_.residentBLASTriangles = packed_.triangleCount;
    stats_.residentBLASNodes = packed_.blasNodeTexels.size()/2;
    stats_.residentBLASBytes = (packed_.triangleTexels.size()+packed_.blasNodeTexels.size())*sizeof(glm::vec4)
        + packed_.blasTriangleIndices.size()*sizeof(float);
    stats_.maximumBLASDepth = packed_.maximumBLASDepth;
    std::size_t keyIndex = 0;
    std::uint64_t newInstanceHash = 1469598103934665603ull;
    std::uint64_t newMaterialHash = 1469598103934665603ull;
    std::unordered_set<const Material*> evaluatedMaterialSources;
    for (std::size_t identity = 0; identity < scene.materialsByIdentity.size(); ++identity)
        HashMaterial(newMaterialHash, scene.materialsByIdentity[identity],
            static_cast<std::uint32_t>(identity + 1u), glm::vec2(1.0f),
            evaluatedMaterialSources, stats_);
    for (const FRenderMeshInstance* instance : validInstances)
    {
        const std::uint64_t asset = instance->mesh->AssetId();
        const auto bake = instanceKeys[keyIndex++].bake;
        HashBytes(newInstanceHash, &bake, sizeof(bake));
        HashBytes(newInstanceHash, &asset, sizeof(asset));
        HashBytes(newInstanceHash, &instance->modelTransform,
                  sizeof(instance->modelTransform));
        HashBytes(newInstanceHash, &instance->objectIdentity,
                  sizeof(instance->objectIdentity));
        HashBytes(newInstanceHash, &instance->castShadow, sizeof(instance->castShadow));
        const std::size_t materialCount = MaterialCount(*instance);
        const bool overridden = instance->materialOverride.has_value();
        HashBytes(newInstanceHash, &materialCount, sizeof(materialCount));
        HashBytes(newInstanceHash, &overridden, sizeof(overridden));
        HashBytes(newMaterialHash, &asset, sizeof(asset));
        HashBytes(newMaterialHash, &materialCount, sizeof(materialCount));
        for (std::size_t slot = 0; slot < materialCount; ++slot)
            HashMaterial(newMaterialHash, MaterialAt(*instance, slot),
                MaterialIdentityAt(*instance, slot), instance->uvTiling,
                evaluatedMaterialSources, stats_);
    }
    packed_.instancesChanged = packed_.blasChanged ||
        newInstanceHash != instanceHash_;
    if (packed_.instancesChanged)
    {
        const auto tlasStart = Clock::now();
        keyIndex = 0;
        packed_.instanceTexels.clear();
        packed_.instanceIdentityTexels.clear();
        std::vector<glm::vec3> minima, maxima;
        std::uint32_t materialBase = 0;
        for (const FRenderMeshInstance* instance : validInstances)
        {
            const auto asset = instanceKeys[keyIndex++];
            const FBLAS& blas = blas_.at(asset);
            const FOffset offset = offsets.at(asset);
            const std::uint32_t materialCount = static_cast<std::uint32_t>(
                MaterialCount(*instance));
            const std::uint32_t overridden =
                instance->materialOverride.has_value() ? 1u : 0u;
            const glm::mat4 inverse = glm::inverse(instance->modelTransform);
            packed_.instanceTexels.emplace_back(inverse[0][0], inverse[1][0],
                inverse[2][0], inverse[3][0]);
            packed_.instanceTexels.emplace_back(inverse[0][1], inverse[1][1],
                inverse[2][1], inverse[3][1]);
            packed_.instanceTexels.emplace_back(inverse[0][2], inverse[1][2],
                inverse[2][2], inverse[3][2]);
            // The fourth inverse-transform row is unused by affine traversal.
            // Mirror exact identity bits here so GL3.3 can stay within its
            // minimum 16 fragment-texture-unit budget without a separate
            // instance-identity sampler. GL4.3 retains the typed identity SSBO.
            packed_.instanceTexels.emplace_back(EncodeUInt(instance->objectIdentity),
                EncodeUInt(materialBase), EncodeUInt(materialCount),
                EncodeUInt(overridden));
            packed_.instanceTexels.emplace_back(static_cast<float>(offset.node),
                static_cast<float>(offset.triangle), static_cast<float>(offset.index),
                static_cast<float>(blas.triangleIndices.size()));
            glm::vec3 worldMinimum(1.0e30f), worldMaximum(-1.0e30f);
            for (int corner = 0; corner < 8; ++corner)
            {
                const glm::vec3 local((corner & 1) ? blas.maximum.x : blas.minimum.x,
                    (corner & 2) ? blas.maximum.y : blas.minimum.y,
                    (corner & 4) ? blas.maximum.z : blas.minimum.z);
                const glm::vec3 world = glm::vec3(
                    instance->modelTransform * glm::vec4(local, 1.0f));
                worldMinimum = glm::min(worldMinimum, world);
                worldMaximum = glm::max(worldMaximum, world);
            }
            packed_.instanceTexels.emplace_back(worldMinimum, blas.closed ? 1.0f : 0.0f);
            packed_.instanceTexels.emplace_back(worldMaximum, instance->castShadow ? 1.f : 0.f);
            packed_.instanceIdentityTexels.emplace_back(instance->objectIdentity,
                materialBase, materialCount, overridden);
            materialBase += materialCount;
            minima.push_back(worldMinimum);
            maxima.push_back(worldMaximum);
        }
        BVH tlas;
        tlas.BuildSAHFromBounds(minima.data(), maxima.data(),
            static_cast<int>(minima.size()), 2, bruteForce ? 0 : 10);
        const auto& nodes = tlas.nodes;
        const auto& order = tlas.triIndices;
        if (order.size() != validInstances.size())
        {
            packed_.valid = false;
            packed_.diagnostic = "Ray scene contains invalid instance bounds";
            return packed_;
        }
        if (nodes.size() > ExactFloatIntegerLimit || order.size() > ExactFloatIntegerLimit)
        {
            packed_.valid = false;
            packed_.diagnostic =
                "Ray TLAS exceeds the exact 24-bit GL33 traversal-index range";
            return packed_;
        }
        packed_.tlasNodeTexels.clear();
        for (const BVHNode& node : nodes)
        {
            if (std::abs(static_cast<long long>(node.leftOrTriStart)) >
                    static_cast<long long>(ExactFloatIntegerLimit) ||
                std::abs(static_cast<long long>(node.rightOrTriCount)) >
                    static_cast<long long>(ExactFloatIntegerLimit))
            {
                packed_.valid = false;
                packed_.diagnostic =
                    "Ray TLAS contains a field outside the exact 24-bit GL33 range";
                return packed_;
            }
            packed_.tlasNodeTexels.emplace_back(node.bbMin,
                static_cast<float>(node.leftOrTriStart));
            packed_.tlasNodeTexels.emplace_back(node.bbMax,
                static_cast<float>(node.rightOrTriCount));
        }
        packed_.tlasInstanceIndices.clear();
        packed_.tlasInstanceIndices.reserve(order.size());
        for (std::uint32_t instance : order)
            packed_.tlasInstanceIndices.push_back(static_cast<float>(instance));
        packed_.tlasDepth = tlas.Depth();
        packed_.instanceCount = static_cast<int>(validInstances.size());
        packed_.instanceRevision = nextInstanceRevision_++;
        instanceHash_ = newInstanceHash;
        ++stats_.tlasBuilds;
        stats_.tlasDepth = packed_.tlasDepth;
        stats_.tlasBuildMicroseconds += Elapsed(tlasStart);
    }

    packed_.materialsChanged = newMaterialHash != materialHash_;
    if (packed_.materialsChanged)
    {
        packed_.materialTexels.clear();
        packed_.primaryOpticsTexels.clear();
        packed_.textureArrayRGBA.clear();
        packed_.textureWidth = packed_.textureHeight = packed_.textureLayerCount = 0;
        packed_.materialCount = 0;

        std::vector<const Material*> textureSources;
        struct ExtraMap { const FMaterialTexturePixels* pixels; bool linear; };
        std::vector<ExtraMap> extraMaps;
        packed_.primaryOpticsTexels.reserve(scene.materialsByIdentity.size() * 2u);
        for (const FResolvedRenderMaterial& material : scene.materialsByIdentity)
        {
            packed_.primaryOpticsTexels.emplace_back(
                material.transmittanceColor, material.opacity);
            packed_.primaryOpticsTexels.emplace_back(material.refraction,
                material.transmittanceDistance,
                material.IsGlass() ? 1.0f : 0.0f,
                material.castRayTracedShadows ? 1.0f : 0.0f);
        }
        for (const FRenderMeshInstance* instance : validInstances)
            for (std::size_t slot = 0; slot < MaterialCount(*instance); ++slot)
            {
                const FResolvedRenderMaterial& material = MaterialAt(*instance, slot);
                if (!HasCPUTexture(material)) continue;
                if (std::find(textureSources.begin(), textureSources.end(), material.source) ==
                    textureSources.end())
                    textureSources.push_back(material.source);
            }
        if (backend_ == ERHIBackend::Vulkan) {
            for (const FRenderMeshInstance* instance : validInstances)
                for (std::size_t slot = 0; slot < MaterialCount(*instance); ++slot) {
                    const Material* source = MaterialAt(*instance, slot).source;
                    if (!source) continue;
                    for (const auto map : {ExtraMap{&source->normalPixels, true}, ExtraMap{&source->ormPixels, true}, ExtraMap{&source->emissivePixels, false}}) {
                        if (map.pixels->width <= 0 || map.pixels->height <= 0 || map.pixels->channels < 1 || map.pixels->channels > 4 ||
                            map.pixels->data.size() < static_cast<std::size_t>(map.pixels->width) * map.pixels->height * map.pixels->channels) continue;
                        if (std::none_of(extraMaps.begin(), extraMaps.end(), [&](const ExtraMap& e) { return e.pixels == map.pixels; }))
                            extraMaps.push_back(map);
                    }
                }
        }
        for (const auto& map : extraMaps) {
            packed_.textureWidth = std::max(packed_.textureWidth, map.pixels->width);
            packed_.textureHeight = std::max(packed_.textureHeight, map.pixels->height);
        }
        for (const Material* source : textureSources)
        {
            packed_.textureWidth = std::max(packed_.textureWidth, source->texWidth);
            packed_.textureHeight = std::max(packed_.textureHeight, source->texHeight);
        }
        packed_.textureLayerCount = static_cast<int>(textureSources.size() + extraMaps.size());
        if (packed_.textureLayerCount > 0)
        {
            const std::size_t width = static_cast<std::size_t>(packed_.textureWidth);
            const std::size_t height = static_cast<std::size_t>(packed_.textureHeight);
            if (width > MaxPackedMaterialAtlasBytes / 4u ||
                height > MaxPackedMaterialAtlasBytes / (width * 4u) ||
                static_cast<std::size_t>(packed_.textureLayerCount) > MaxPackedMaterialAtlasBytes /
                    (width * height * 4u))
            {
                packed_.valid = false;
                packed_.diagnostic =
                    "Ray material atlas exceeds the bounded 256 MiB GL33 packing budget";
                return packed_;
            }
            const std::size_t layerBytes = width * height * 4u;
            packed_.textureArrayRGBA.resize(layerBytes * packed_.textureLayerCount);
            for (std::size_t layer = 0; layer < textureSources.size(); ++layer)
            {
                const Material& source = *textureSources[layer];
                const std::vector<unsigned char> resampled = ResampleRGBA8ToLayer(
                    source, packed_.textureWidth, packed_.textureHeight);
                std::copy(resampled.begin(), resampled.end(),
                    packed_.textureArrayRGBA.begin() + layer * layerBytes);
            }
            for (std::size_t i = 0; i < extraMaps.size(); ++i) {
                const auto& map = extraMaps[i];
                Material tmp; tmp.texData = map.pixels->data; tmp.texWidth = map.pixels->width;
                tmp.texHeight = map.pixels->height; tmp.texChannels = map.pixels->channels;
                auto rgba = ResampleRGBA8ToLayer(tmp, packed_.textureWidth, packed_.textureHeight);
                if (map.linear) for (std::size_t k = 0; k < rgba.size(); k += 4)
                    for (int c = 0; c < 3; ++c) {
                        const float v = rgba[k+c] / 255.0f;
                        const float encoded = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f/2.4f) - 0.055f;
                        rgba[k+c] = static_cast<unsigned char>(std::round(encoded * 255.0f));
                    }
                std::copy(rgba.begin(), rgba.end(), packed_.textureArrayRGBA.begin() + (textureSources.size() + i) * layerBytes);
            }
        }

        auto extraLayer = [&](const FMaterialTexturePixels* pixels) -> float {
            const auto it = std::find_if(extraMaps.begin(), extraMaps.end(), [&](const ExtraMap& e) { return e.pixels == pixels; });
            return it == extraMaps.end() ? -1.0f : static_cast<float>(textureSources.size() + (it - extraMaps.begin()));
        };
        for (const FRenderMeshInstance* instance : validInstances)
            for (std::size_t slot = 0; slot < MaterialCount(*instance); ++slot)
            {
                const FResolvedRenderMaterial& material = MaterialAt(*instance, slot);
                int layer = -1;
                glm::vec2 sourceTiling(1.0f);
                float repeat = 1.0f;
                if (material.source)
                {
                    sourceTiling = material.source->uvTiling;
                    repeat = material.source->wrapMode == EWrapMode::Repeat ? 1.0f : 0.0f;
                    const auto found = std::find(textureSources.begin(), textureSources.end(),
                        material.source);
                    if (found != textureSources.end())
                        layer = static_cast<int>(found - textureSources.begin());
                }
                const float identity = EncodeUInt(MaterialIdentityAt(*instance, slot));
                if (backend_ == ERHIBackend::Vulkan) {
                    packed_.materialTexels.emplace_back(material.baseColor, material.roughness);
                    packed_.materialTexels.emplace_back(material.metallic, material.microOcclusion, material.ao, material.specular);
                    packed_.materialTexels.emplace_back(0.0f, 0.0f, 0.0f, identity);
                } else {
                    const auto phong = material.Phong();
                    packed_.materialTexels.emplace_back(phong.kd, PhongMirrorFactor(phong));
                    // The GL hit shader applies AO to the texture-resolved diffuse color.
                    packed_.materialTexels.emplace_back(material.ao, 0.0f, 0.0f, phong.shininess);
                    packed_.materialTexels.emplace_back(phong.ks * phong.microOcclusion, identity);
                }
                packed_.materialTexels.emplace_back(material.emissive,
                    static_cast<float>(layer));
                packed_.materialTexels.emplace_back(instance->uvTiling * sourceTiling,
                    repeat, 0.0f);
                const Material* mapSource = material.source;
                packed_.materialTexels.emplace_back(mapSource ? extraLayer(&mapSource->normalPixels) : -1.0f,
                    mapSource ? extraLayer(&mapSource->ormPixels) : -1.0f,
                    mapSource ? extraLayer(&mapSource->emissivePixels) : -1.0f, 0.0f);
                packed_.materialTexels.emplace_back(
                    material.transmittanceColor, material.opacity);
                packed_.materialTexels.emplace_back(material.refraction,
                    material.transmittanceDistance,
                    // Negative optics type excludes this slot even in a mixed-material BLAS.
                    material.IsAlphaBlended() ? -1.0f : material.IsGlass() ? 1.0f : 0.0f,
                    material.castRayTracedShadows ? 1.0f : 0.0f);
                ++packed_.materialCount;
            }
        packed_.materialRevision = nextMaterialRevision_++;
        materialHash_ = newMaterialHash;
    }
    keyIndex = 0;
    std::unordered_set<std::string> warningKeys;
    for (const FRenderMeshInstance* instance : validInstances)
    {
        if (blas_.at(instanceKeys[keyIndex++]).closed) continue;
        for (std::size_t slot = 0; slot < MaterialCount(*instance); ++slot)
        {
            const FResolvedRenderMaterial& material = MaterialAt(*instance, slot);
            if (!material.IsGlass()) continue;
            const std::string key = std::to_string(instance->mesh->AssetId()) + ":" +
                std::to_string(MaterialIdentityAt(*instance, slot));
            if (warningKeys.insert(key).second)
                packed_.warnings.push_back("Translucent material " +
                    std::to_string(MaterialIdentityAt(*instance, slot)) + " on mesh " +
                    std::to_string(instance->mesh->AssetId()) +
                    " is not a closed triangle volume; using reflection fallback");
        }
    }
    return packed_;
}

void FRaySceneCache::Clear()
{
    interactiveKeys_.clear();
    stats_.blasReleases += blas_.size();
    blas_.clear();
    geometryChecks_.clear();
    failedBakes_.clear();
    packed_ = {};
    blasSetHash_ = 0;
    instanceHash_ = 0;
    materialHash_ = 0;
    bakes_ = {};
    stats_.residentBLAS = stats_.residentBakedTriangles = 0;
    stats_.residentBLASTriangles = stats_.residentBLASNodes = stats_.residentBLASBytes = 0;
    stats_.maximumBLASDepth = stats_.tlasDepth = 0;
}
