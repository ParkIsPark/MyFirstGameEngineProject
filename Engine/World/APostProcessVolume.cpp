#include "APostProcessVolume.h"
#include "UWorld.h"
#include "../Physics/UBoxComponent.h"
#include "../Physics/USphereComponent.h"
#include "../Physics/UPrimitiveComponent.h"
#include "../Render/RenderingThread.h"
#include <cassert>
#include <unordered_map>
#include "../Serialization/FWorldSerializer.h"
#include "FArchive.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

REGISTER_ACTOR("PostProcessVolume", APostProcessVolume)
REGISTER_COMPONENT("PostProcessComponent", UPostProcessComponent)

void FPostProcessVolumeProperties::Serialize(FArchive& ar) {
    ar.Field("Priority", Priority); ar.Field("BlendRadius", BlendRadius);
    ar.Field("BlendWeight", BlendWeight); ar.Field("Unbound", bUnbound); ar.Field("VolumeEnabled", bEnabled);
    FWorldSerializer::SerializePostProcess(ar, Settings);
}
void APostProcessVolume::Serialize(FArchive& ar) {
    AActor::Serialize(ar); ar.Field("HalfExtents", HalfExtents); FPostProcessVolumeProperties::Serialize(ar);
}
void UPostProcessComponent::Serialize(FArchive& ar) {
    USceneComponent::Serialize(ar); FPostProcessVolumeProperties::Serialize(ar);
}
void RegisterPostProcessVolumeTypes() {
    FActorFactory::Register("PostProcessVolume", []() -> AActor* { return new APostProcessVolume(); });
    FComponentFactory::Register("PostProcessComponent", []() -> UActorComponent* { return new UPostProcessComponent(); });
}

namespace {
struct Entry { const FPostProcessVolumeProperties* volume; const USceneComponent* shape; glm::vec3 extents; float sphere; const AActor* owner; size_t ordinal; size_t actorIndex; const UPrimitiveComponent* primitive; };
float DistanceBox(const glm::vec3& point, const glm::mat4& m, glm::vec3 extents) {
    // A parent with nonuniform scale and a rotated child can shear the world box.
    // Minimize distance over each face, edge and vertex of the transformed box.
    const glm::vec3 delta = point - glm::vec3(m[3]);
    const glm::vec3 axis[] = {glm::vec3(m[0]), glm::vec3(m[1]), glm::vec3(m[2])};
    extents = glm::abs(extents);
    const float lengths[] = {glm::length(axis[0]), glm::length(axis[1]), glm::length(axis[2])};
    if (lengths[0] > 1.e-7f && lengths[1] > 1.e-7f && lengths[2] > 1.e-7f &&
        std::abs(glm::dot(axis[0], axis[1])) < 1.e-6f * lengths[0] * lengths[1] &&
        std::abs(glm::dot(axis[0], axis[2])) < 1.e-6f * lengths[0] * lengths[2] &&
        std::abs(glm::dot(axis[1], axis[2])) < 1.e-6f * lengths[1] * lengths[2]) {
        glm::vec3 outside;
        for (int i = 0; i < 3; ++i)
            outside[i] = std::max(0.f, std::abs(glm::dot(delta, axis[i])) / lengths[i] - extents[i] * lengths[i]);
        const float distance = glm::length(outside);
        return distance < 1.e-5f ? 0.f : distance;
    }
    float best = std::numeric_limits<float>::infinity();
    for (int state = 0; state < 27; ++state) {
        int code = state, count = 0, freeAxis[3]; glm::vec3 residual = delta;
        for (int i = 0; i != 3; ++i) {
            const int mode = code % 3; code /= 3;
            if (mode == 0) freeAxis[count++] = i;
            else residual -= axis[i] * (mode == 1 ? -extents[i] : extents[i]);
        }
        float augmented[3][4] = {};
        for (int i = 0; i < count; ++i) {
            for (int j = 0; j < count; ++j) augmented[i][j] = glm::dot(axis[freeAxis[i]], axis[freeAxis[j]]);
            augmented[i][count] = glm::dot(axis[freeAxis[i]], residual);
        }
        bool valid = true;
        for (int i = 0; i < count && valid; ++i) {
            int pivot = i;
            for (int j = i + 1; j < count; ++j) if (std::abs(augmented[j][i]) > std::abs(augmented[pivot][i])) pivot = j;
            if (std::abs(augmented[pivot][i]) < 1.e-12f) { valid = false; break; }
            for (int j = i; j <= count; ++j) std::swap(augmented[i][j], augmented[pivot][j]);
            const float divisor = augmented[i][i];
            for (int j = i; j <= count; ++j) augmented[i][j] /= divisor;
            for (int k = 0; k < count; ++k) if (k != i) {
                const float factor = augmented[k][i];
                for (int j = i; j <= count; ++j) augmented[k][j] -= factor * augmented[i][j];
            }
        }
        for (int i = 0; i < count && valid; ++i) {
            const float coordinate = augmented[i][count];
            if (std::abs(coordinate) > extents[freeAxis[i]] + 1.e-5f) valid = false;
            else residual -= axis[freeAxis[i]] * coordinate;
        }
        if (valid) best = std::min(best, glm::length(residual));
    }
    return best < 1.e-5f ? 0.f : best;
}
float Weight(const Entry& e, const glm::vec3& eye) {
    const auto& v = *e.volume;
    if (!v.bEnabled || !std::isfinite(v.BlendWeight)) return 0.f;
    float weight = std::clamp(v.BlendWeight, 0.f, 1.f);
    if (v.bUnbound || !e.shape) return weight;
    float radius = std::isfinite(v.BlendRadius) ? std::max(0.f, v.BlendRadius) : 0.f;
    float distance;
    if (e.sphere > 0.f) {
        const auto& m = e.shape->GetWorldMatrix();
        float scale = std::min({glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2]))});
        distance = std::max(0.f, glm::length(eye - glm::vec3(m[3])) - e.sphere * scale);
    } else if (e.primitive) {
        glm::vec3 lo, hi; e.primitive->GetWorldBounds(lo, hi);
        // Unreal's primitive with no collision shape uses its expanded bounds
        // as a broad-phase gate, then reports zero distance within that gate.
        if (glm::any(glm::lessThan(eye, lo - glm::vec3(radius))) ||
            glm::any(glm::greaterThan(eye, hi + glm::vec3(radius)))) return 0.f;
        distance = 0.f;
    } else distance = DistanceBox(eye, e.shape->GetWorldMatrix(), e.extents);
    if (distance > radius) return 0.f;
    if (radius >= 1.f) weight *= 1.f - distance / radius;
    return weight;
}
void Apply(FPostProcessSettings& dst, const FPostProcessSettings& src, float w, float projectExposure) {
#define LERP(name) if (src.bOverride_##name) dst.name += (src.name - dst.name) * w
#define SET(name) if (src.bOverride_##name) dst.name = src.name
    SET(ExposureMethod); SET(bFXAA);
    if (src.bOverride_ExposureBiasEV) {
        const float base = dst.HasExposureBiasEV() ? dst.GetExposureBiasEV() : projectExposure;
        dst.SetExposureBiasEV(base + (src.GetExposureBiasEV() - base) * w);
    }
    LERP(AutoExposureMinEV); LERP(AutoExposureMaxEV); LERP(SpeedUp); LERP(SpeedDown);
    LERP(BloomIntensity); LERP(BloomThreshold); LERP(BloomSize); LERP(Contrast); LERP(Saturation);
    LERP(VignetteIntensity); LERP(VignetteRadius);
#undef LERP
#undef SET
    if (src.bOverride_Filters) for (const auto& filter : src.Filters) {
        const float alpha = std::isfinite(filter.Weight) ? std::clamp(filter.Weight, 0.f, 1.f) * w : 0.f;
        if (alpha <= 0.f) continue;
        auto found = std::find_if(dst.Filters.begin(), dst.Filters.end(), [&](const FPostProcessFilterSettings& existing) {
            return existing.Type == filter.Type && existing.Location == filter.Location;
        });
        if (found == dst.Filters.end()) {
            auto initial = filter; initial.Weight = alpha; dst.Filters.push_back(initial);
        } else {
            const float previous = std::isfinite(found->Weight) ? std::clamp(found->Weight, 0.f, 1.f) : 0.f;
            found->Weight = previous + (1.f - previous) * alpha;
            found->Params += (filter.Params - found->Params) * alpha;
        }
    }
}
}
FPostProcessSettings BlendPostProcessVolumes(const UWorld& world, const glm::vec3& eye, float projectExposure) {
    assert(IsInGameThread());
    FPostProcessSettings result = world.PostProcessSettings;
    if (world.PostProcessVolumes().empty()) return result;
    std::unordered_map<const AActor*, size_t> actorIndices;
    const auto& actors = world.GetScene().Actors;
    for (size_t i = 0; i < actors.size(); ++i) actorIndices.emplace(actors[i], i);
    std::vector<Entry> entries;
    for (const auto* registered : world.PostProcessVolumes()) {
        if (const auto* volume = dynamic_cast<const APostProcessVolume*>(registered)) {
            const auto index = actorIndices.find(volume);
            if (index == actorIndices.end()) continue;
            entries.push_back({volume, volume->RootComponent, volume->HalfExtents, 0.f, volume, 0, index->second, nullptr});
        }
        else if (const auto* component = dynamic_cast<const UPostProcessComponent*>(registered)) {
            if (!component->IsEnabled()) continue;
            const auto* box = dynamic_cast<const UBoxComponent*>(component->attachParent);
            const auto* sphere = dynamic_cast<const USphereComponent*>(component->attachParent);
            const auto* primitive = !box && !sphere ? dynamic_cast<const UPrimitiveComponent*>(component->attachParent) : nullptr;
            const AActor* owner = component->GetOwner();
            const auto index = actorIndices.find(owner);
            if (index == actorIndices.end()) continue;
            size_t ordinal = 1;
            if (owner) for (const auto& candidate : owner->Components()) {
                if (candidate.get() == component) break;
                ++ordinal;
            }
            entries.push_back({component, box ? static_cast<const USceneComponent*>(box) : sphere ? static_cast<const USceneComponent*>(sphere) : primitive,
                               box ? box->halfExtents : glm::vec3(0.f), sphere ? sphere->radius : 0.f, owner, ordinal, index->second, primitive});
        }
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        const float ap = std::isfinite(a.volume->Priority) ? a.volume->Priority : 0.f;
        const float bp = std::isfinite(b.volume->Priority) ? b.volume->Priority : 0.f;
        if (ap != bp) return ap < bp;
        const bool au = a.volume->bUnbound || !a.shape, bu = b.volume->bUnbound || !b.shape;
        if (au != bu) return au;
        const auto size = [](const Entry& e) {
            if (!e.shape) return 0.f;
            if (e.primitive) {
                glm::vec3 lo, hi; e.primitive->GetWorldBounds(lo, hi);
                const glm::vec3 dimensions = hi - lo;
                return dimensions.x * dimensions.y * dimensions.z;
            }
            const auto& m = e.shape->GetWorldMatrix();
            glm::vec3 extent;
            if (e.sphere > 0.f) {
                const float scale = std::max({glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2]))});
                extent = glm::vec3(e.sphere * scale);
            } else {
                extent = glm::abs(glm::vec3(m[0])) * std::abs(e.extents.x) + glm::abs(glm::vec3(m[1])) * std::abs(e.extents.y) + glm::abs(glm::vec3(m[2])) * std::abs(e.extents.z);
            }
            return 8.f * extent.x * extent.y * extent.z;
        };
        const float as = au ? 0.f : size(a), bs = bu ? 0.f : size(b);
        if (as != bs) return as > bs;
        if (a.actorIndex != b.actorIndex) return a.actorIndex < b.actorIndex;
        return a.ordinal < b.ordinal;
    });
    for (const auto& entry : entries) { float w = Weight(entry, eye); if (w > 0.f) Apply(result, entry.volume->Settings, w, projectExposure); }
    return result;
}

FPostProcessSettings UWorld::ResolvePostProcessSettings(const glm::vec3& eye, float projectExposure) const {
    assert(IsInGameThread());
    return BlendPostProcessVolumes(*this, eye, projectExposure);
}
