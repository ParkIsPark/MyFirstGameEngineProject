// Current complete recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name MaterialOpticsTest
#include "AActor.h"
#include "FArchive.h"
#include "FRenderOutputs.h"
#include "FRenderMath.h"
#include "FRenderScene.h"
#include "Material.h"
#include "UMaterial.h"
#include "UMesh.h"
#include "UMeshComponent.h"
#include "UWorld.h"
#include "RenderingThread.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <atomic>
#include <chrono>
#include <future>
#include <thread>

namespace
{
bool Near(float lhs, float rhs) { return std::fabs(lhs - rhs) < 1.0e-6f; }
bool Near(const glm::vec3& lhs, const glm::vec3& rhs)
{
    return Near(lhs.x, rhs.x) && Near(lhs.y, rhs.y) && Near(lhs.z, rhs.z);
}
}

int main()
{
    // Mutations caught: additive mirrors, glass double-counting local energy,
    // or ray-backend failure leaving a surface black/invisible.
    const auto ordinary = ResolveMaterialOpticalWeights(false, 1.0f, 0.0f, 1.0f, true);
    assert(Near(ordinary.local, 1.0f) && Near(ordinary.mirror, 0.0f) &&
           Near(ordinary.transmission, 0.0f));
    const auto halfMirror = ResolveMaterialOpticalWeights(false, 1.0f, 0.5f, 1.0f, true);
    assert(Near(halfMirror.local, 0.5f) && Near(halfMirror.mirror, 0.5f) &&
           Near(halfMirror.transmission, 0.0f));
    const auto fullMirror = ResolveMaterialOpticalWeights(false, 1.0f, 1.0f, 1.0f, true);
    assert(Near(fullMirror.local, 0.0f) && Near(fullMirror.mirror, 1.0f) &&
           Near(fullMirror.transmission, 0.0f));
    const auto fullGlass = ResolveMaterialOpticalWeights(true, 0.0f, 1.0f, 1.0f, true);
    assert(Near(fullGlass.local, 0.0f) && Near(fullGlass.mirror, 0.0f) &&
           Near(fullGlass.transmission, 1.0f));
    const auto mixed = ResolveMaterialOpticalWeights(true, 0.25f, 0.5f, 1.0f, true);
    assert(Near(mixed.local, 0.125f) && Near(mixed.mirror, 0.125f) &&
           Near(mixed.transmission, 0.75f));
    const auto fallback = ResolveMaterialOpticalWeights(true, 0.0f, 1.0f, 1.0f, false);
    assert(Near(fallback.local, 1.0f) && Near(fallback.mirror, 0.0f) &&
           Near(fallback.transmission, 0.0f));

    // Mutations caught: treating UV/normal seam duplicates as boundary edges,
    // or accepting a genuinely open indexed surface as a dielectric volume.
    std::unique_ptr<UMesh> closedCube(UMesh::GenerateCube(glm::vec3(1.0f)));
    assert(IsClosedTriangleMesh(*closedCube));
    std::unique_ptr<UMesh> epsilonSeamCube(UMesh::GenerateCube(glm::vec3(1.0f)));
    bool perturbedSeamDuplicate = false;
    for (std::size_t i = 0; i < epsilonSeamCube->vertices.size() && !perturbedSeamDuplicate; ++i)
        for (std::size_t j = i + 1; j < epsilonSeamCube->vertices.size(); ++j)
            if (epsilonSeamCube->vertices[i].position == epsilonSeamCube->vertices[j].position)
            {
                epsilonSeamCube->vertices[j].position.x += 0.75e-5f;
                perturbedSeamDuplicate = true;
                break;
            }
    if (!perturbedSeamDuplicate || !IsClosedTriangleMesh(*epsilonSeamCube))
    {
        std::fprintf(stderr, "epsilon seam canonicalization failed (duplicate=%d)\n",
                     perturbedSeamDuplicate ? 1 : 0);
        return 1;
    }
    closedCube->indices.resize(closedCube->indices.size() - 3u);
    closedCube->MarkGeometryDirty();
    assert(!IsClosedTriangleMesh(*closedCube));

    // Mutations caught: accepting unknown blend tokens or widening/narrowing
    // any author-facing optical clamp.
    Material invalid;
    FLoadArchive invalidArchive(
        "blendMode = Additive\nopacity = -2\nrefraction = 9\n"
        "transmittanceColor = 0 -1 4\ntransmittanceDistance = 0\n");
    invalid.Serialize(invalidArchive);
    assert(invalid.blendMode == EMaterialBlendMode::Opaque);
    assert(Near(invalid.opacity, 0.0f));
    assert(Near(invalid.refraction, 2.42f));
    assert(Near(invalid.transmittanceColor, {0.0001f, 0.0001f, 1.0f}));
    assert(Near(invalid.transmittanceDistance, 0.0001f));

    Material upperLower;
    upperLower.opacity = 2.0f;
    upperLower.refraction = 0.5f;
    upperLower.transmittanceColor = {2.0f, 0.5f, 0.00001f};
    upperLower.transmittanceDistance = -3.0f;
    upperLower.SanitizeOptics();
    assert(Near(upperLower.opacity, 1.0f));
    assert(Near(upperLower.refraction, 1.0f));
    assert(Near(upperLower.transmittanceColor, {1.0f, 0.5f, 0.0001f}));
    assert(Near(upperLower.transmittanceDistance, 0.0001f));

    // Mutation caught: per-frame extraction using unsanitized source values or
    // omitting one of the clear-glass fields from its scalar-only snapshot.
    UWorld world;
    auto* actor = new AActor();
    auto* component = new UMeshComponent();
    component->mesh = UMesh::GenerateCube(glm::vec3(1.0f));
    component->hasMaterialOverride = true;
    component->materialOverride.blendMode = EMaterialBlendMode::Translucent;
    component->materialOverride.rayTracedGlass = true;
    component->materialOverride.opacity = -1.0f;
    component->materialOverride.refraction = 3.0f;
    component->materialOverride.transmittanceColor = {0.8f, 0.0f, 1.4f};
    component->materialOverride.transmittanceDistance = 0.0f;
    component->materialOverride.castRayTracedShadows = false;
    const std::uint64_t sourceRevision = component->materialOverride.RuntimeRevision();
    actor->SetMesh(component);
    world.Spawn(actor);
    const FRenderScene scene = ExtractRenderScene(world, world.GetCamera());
    assert(scene.meshes.size() == 1 && scene.meshes[0].materialOverride.has_value());
    const FResolvedRenderMaterial& resolved = *scene.meshes[0].materialOverride;
    assert(resolved.IsGlass() && !resolved.IsAlphaBlended());
    Material legacy;
    FLoadArchive glassFile("blendMode = Translucent\nopacity = 0.2\nrefraction = 1.52\n");
    legacy.Serialize(glassFile);
    assert(ResolveRenderMaterial(legacy).IsGlass());
    legacy.rayTracedGlass = false;
    FSaveArchive alphaFile;
    legacy.Serialize(alphaFile);
    const auto alphaText = alphaFile.str();
    FLoadArchive alphaRead(alphaText);
    Material alpha;
    alpha.Serialize(alphaRead);
    assert(ResolveRenderMaterial(alpha).IsAlphaBlended());
    alpha.opacity = 1.0f;
    assert(!ResolveRenderMaterial(alpha).IsAlphaBlended());
    alpha.opacity = 0.5f;
    alpha.blendMode = EMaterialBlendMode::Opaque;
    assert(!ResolveRenderMaterial(alpha).IsAlphaBlended());
    assert(Near(resolved.opacity, 0.0f) && Near(resolved.refraction, 2.42f));
    assert(Near(resolved.transmittanceColor, {0.8f, 0.0001f, 1.0f}));
    assert(Near(resolved.transmittanceDistance, 0.0001f));
    assert(!resolved.castRayTracedShadows && resolved.runtimeRevision == sourceRevision);
    assert(resolved.source == &component->materialOverride && resolved.source->texData.empty());

    FLogicalGBufferSample logical;
    assert(logical.blendMode == EMaterialBlendMode::Opaque && Near(logical.opacity, 1.0f));
    assert(Near(logical.refraction, 1.52f) && Near(logical.transmittanceColor, glm::vec3(1.0f)));
    assert(Near(logical.transmittanceDistance, 1.0f) && logical.castRayTracedShadows);

    // Mutations caught: serializing the runtime-only revision or failing to
    // invalidate material/texture reload consumers.
    Material reloaded;
    const std::uint64_t beforeMaterialLoad = reloaded.RuntimeRevision();
    FLoadArchive materialReload("opacity = 0.5\n");
    reloaded.Serialize(materialReload);
    assert(reloaded.RuntimeRevision() > beforeMaterialLoad);
    FSaveArchive serialized;
    reloaded.Serialize(serialized);
    assert(serialized.str().find("Revision") == std::string::npos &&
           serialized.str().find("revision") == std::string::npos);
    const std::uint64_t beforeTextureReload = reloaded.RuntimeRevision();
    const auto beforeEmptyLoad = UMaterial::TextureLoadStats();
    UMaterial::LoadTexture(reloaded);
    const auto afterEmptyLoad = UMaterial::TextureLoadStats();
    assert(reloaded.RuntimeRevision() == beforeTextureReload &&
           afterEmptyLoad.flushes == beforeEmptyLoad.flushes && afterEmptyLoad.decodes == beforeEmptyLoad.decodes);
    // Textures created by older paths may not have cache metadata. Clearing
    // their path must still remove the stale pixels.
    reloaded.texData = {1,2,3}; reloaded.texWidth = reloaded.texHeight = 1; reloaded.texChannels = 3;
    UMaterial::LoadTexture(reloaded);
    assert(reloaded.texData.empty() && reloaded.texWidth == 0);

    const char* mapPath = "material_optics_cache.tmp.ppm";
    const char* missingPath = "material_optics_missing.tmp.ppm";
    { std::ofstream out(mapPath, std::ios::binary); out << "P6\n1 1\n255\n"; const char rgb[] = {char(128),char(64),char(192)}; out.write(rgb,3); }
    const std::string fields = std::string("HasMatOverride = 1\nbaseColorTex = ") + mapPath +
        "\nnormalTex = " + mapPath + "\normTex = " + mapPath + "\nemissiveTex = " + mapPath + "\n";
    StartRenderingThread(ERenderThreadMode::On, {});
    assert(IsRenderingThreadRunning());
    const auto beforeCache = UMaterial::TextureLoadStats();
    UMeshComponent firstOverride, secondOverride;
    FLoadArchive firstLoad(fields); firstOverride.Serialize(firstLoad);
    const auto afterFirst = UMaterial::TextureLoadStats();
    FLoadArchive secondLoad(fields); secondOverride.Serialize(secondLoad);
    const auto afterSecond = UMaterial::TextureLoadStats();
    assert(afterFirst.decodes == beforeCache.decodes + 1 && afterSecond.decodes == afterFirst.decodes);
    assert(afterFirst.flushes == beforeCache.flushes + 1);
    assert(afterSecond.cacheHits >= afterFirst.cacheHits + 4 && afterSecond.flushes == afterFirst.flushes);
    assert(firstOverride.materialOverride.normalPixels.data == secondOverride.materialOverride.normalPixels.data &&
           !secondOverride.materialOverride.normalPixels.data.empty());
    Material clone = firstOverride.materialOverride;
    const auto cloneRevision = clone.RuntimeRevision();
    UMaterial::LoadTextureForDeserialization(clone);
    assert(clone.RuntimeRevision() == cloneRevision && UMaterial::TextureLoadStats().decodes == afterSecond.decodes);
    Material missingA, missingB; missingA.normalTexPath = missingPath; missingB.ormTexPath = missingPath;
    const auto beforeMissing = UMaterial::TextureLoadStats();
    UMaterial::LoadTextureForDeserialization(missingA); UMaterial::LoadTextureForDeserialization(missingB);
    const auto afterMissing = UMaterial::TextureLoadStats();
    assert(afterMissing.warnings == beforeMissing.warnings + 1 && afterMissing.decodes == beforeMissing.decodes + 1);
    { std::ofstream out(mapPath, std::ios::binary); out << "P6\n2 1\n255\n"; const char rgb[] = {1,2,3,4,5,6}; out.write(rgb,6); }
    UMaterial::LoadTextureForDeserialization(secondOverride.materialOverride);
    const auto afterChange = UMaterial::TextureLoadStats();
    assert(afterChange.decodes == afterSecond.decodes + 2 && secondOverride.materialOverride.normalPixels.width == 2);
    assert(afterChange.flushes == afterSecond.flushes + 2); // missing file and changed file are cache misses
    // A fresh ownerless component deserialized from resident paths must not
    // wait for unrelated queued render work.
    std::promise<void> detachedStarted, detachedRelease;
    auto detachedStartedFuture = detachedStarted.get_future();
    auto detachedReleaseFuture = detachedRelease.get_future().share();
    std::atomic<bool> detachedWorkCompleted{false};
    SubmitRenderingCommand("fresh deserialize cache probe", [&] {
        detachedStarted.set_value(); detachedReleaseFuture.wait(); detachedWorkCompleted.store(true);
    });
    detachedStartedFuture.wait();
    std::thread detachedReleaseWorker([&] { std::this_thread::sleep_for(std::chrono::milliseconds(1000)); detachedRelease.set_value(); });
    UMeshComponent detachedComponent;
    FLoadArchive detachedLoad(fields); detachedComponent.Serialize(detachedLoad);
    const bool freshReturnedWithoutDrain = !detachedWorkCompleted.load();
    detachedReleaseWorker.join();
    assert(freshReturnedWithoutDrain);

    // A live owned component must drain an in-flight frame before Serialize
    // changes even its ordinary fields.
    AActor liveOwner;
    auto* liveComponent = new UMeshComponent();
    liveOwner.SetMesh(liveComponent);
    std::promise<void> started, release;
    auto startedFuture = started.get_future();
    auto releaseFuture = release.get_future().share();
    std::atomic<bool> completed{false};
    SubmitRenderingCommand("owned deserialize barrier probe", [&] {
        started.set_value(); releaseFuture.wait(); completed.store(true);
    });
    startedFuture.wait();
    std::thread releaseWorker([&] { std::this_thread::sleep_for(std::chrono::milliseconds(1000)); release.set_value(); });
    FLoadArchive ownedLoad(fields); liveComponent->Serialize(ownedLoad);
    const bool drainedBeforeMutation = completed.load();
    releaseWorker.join();
    assert(drainedBeforeMutation);
    StopRenderingThread();
    std::remove(mapPath);

    std::remove("material_optics_format2.tmp.material");
    Material authored;
    authored.blendMode = EMaterialBlendMode::Translucent;
    authored.opacity = 0.1f;
    authored.refraction = 1.33f;
    authored.transmittanceColor = {0.9f, 0.7f, 0.5f};
    authored.transmittanceDistance = 4.0f;
    authored.castRayTracedShadows = false;
    assert(UMaterial::Save("material_optics_format2.tmp.material", authored));
    std::ifstream file("material_optics_format2.tmp.material");
    const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    file.close();
    assert(text.find("MaterialFormat = 2") == 0);
    Material* loaded = UMaterial::Resolve("material_optics_format2.tmp.material");
    assert(loaded && loaded->blendMode == authored.blendMode && Near(loaded->opacity, authored.opacity));
    assert(Near(loaded->refraction, authored.refraction) &&
           Near(loaded->transmittanceColor, authored.transmittanceColor));
    assert(Near(loaded->transmittanceDistance, authored.transmittanceDistance) &&
           loaded->castRayTracedShadows == authored.castRayTracedShadows);
    std::remove("material_optics_format2.tmp.material");

    std::puts("MaterialOpticsTest passed");
    return 0;
}
