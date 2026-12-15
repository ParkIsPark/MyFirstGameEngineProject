// Run with Test/RunStandaloneTests.ps1 -Name PostProcessVolumeTest after the Debug Win32 build.
#include "APostProcessVolume.h"
#include "UWorld.h"
#include "FWorldSerializer.h"
#include "FArchive.h"
#include "UBoxComponent.h"
#include "USphereComponent.h"
#include "UMeshComponent.h"
#include "UMesh.h"
#include <cassert>
#include <cmath>
#include <memory>

static bool Near(float a, float b) { return std::abs(a - b) < .0001f; }
int main() {
    std::unique_ptr<AActor> createdActor(FActorFactory::Create("PostProcessVolume"));
    std::unique_ptr<UActorComponent> createdComponent(FComponentFactory::Create("PostProcessComponent"));
    assert(dynamic_cast<APostProcessVolume*>(createdActor.get()) && dynamic_cast<UPostProcessComponent*>(createdComponent.get()));
    assert(!static_cast<APostProcessVolume*>(createdActor.get())->bUnbound);
    assert(static_cast<UPostProcessComponent*>(createdComponent.get())->bUnbound);
    assert(Near(static_cast<APostProcessVolume*>(createdActor.get())->BlendRadius, 1.f));
    UWorld world;
    auto* volume = new APostProcessVolume(); volume->name = "volume";
    volume->HalfExtents = glm::vec3(1.f); volume->BlendRadius = 4.f;
    volume->Settings.bOverride_Saturation = true; volume->Settings.Saturation = 0.f;
    volume->Settings.bOverride_Filters = true;
    volume->Settings.Filters.push_back({EPostProcessFilter::Grayscale, EPostProcessLocation::AfterTonemap, .8f, 0.f});
    world.Spawn(volume);
    auto sample = [&](float x) { return world.ResolvePostProcessSettings(glm::vec3(x,0,0), 0.f); };
    assert(Near(sample(5.f).Saturation, 1.f));
    assert(Near(sample(3.f).Saturation, .5f));
    assert(Near(sample(1.f).Saturation, 0.f));
    assert(Near(sample(3.f).Filters.at(0).Weight, .4f));
    assert(Near(sample(3.f).Contrast, 1.f));
    volume->BlendWeight = .5f; assert(Near(sample(0.f).Saturation, .5f));
    volume->Settings.SetExposureBiasEV(4.f);
    assert(Near(BlendPostProcessVolumes(world, glm::vec3(0.f), 2.f).GetExposureBiasEV(), 3.f));
    volume->Settings.bOverride_ExposureBiasEV = false;
    volume->bUnbound = true; assert(Near(sample(100.f).Saturation, .5f));
    volume->bEnabled = false; assert(Near(sample(100.f).Saturation, 1.f)); volume->bEnabled = true;
    volume->BlendWeight = 1.f;
    auto* higher = new APostProcessVolume(); higher->name = "higher"; higher->bUnbound = true;
    higher->Priority = 10.f; higher->Settings.bOverride_Saturation = true; higher->Settings.Saturation = .75f;
    higher->Settings.bOverride_Filters = true;
    higher->Settings.Filters.push_back({EPostProcessFilter::Grayscale, EPostProcessLocation::AfterTonemap, .6f, 2.f});
    world.Spawn(higher); assert(Near(sample(0.f).Saturation, .75f));
    assert(sample(0.f).Filters.size() == 1 && Near(sample(0.f).Filters[0].Weight, .92f) && Near(sample(0.f).Filters[0].Params, 1.2f));
    higher->BlendWeight = .5f; assert(Near(sample(0.f).Saturation, .375f));
    assert(Near(sample(0.f).Filters[0].Weight, .86f));
    higher->Settings.Filters.push_back({EPostProcessFilter::Grayscale, EPostProcessLocation::BeforeTonemap, .8f, 0.f});
    assert(sample(0.f).Filters.size() == 2);
    higher->Settings.Filters.pop_back();
    auto* actor = new AActor(); actor->name = "component";
    auto* box = new UBoxComponent(); box->halfExtents = glm::vec3(1.f); actor->SetPhysics(box);
    auto& pp = actor->AddComponent<UPostProcessComponent>(); pp.AttachTo(box); pp.bUnbound = false; pp.Priority = 20.f;
    pp.Settings.bOverride_Contrast = true; pp.Settings.Contrast = 2.f; world.Spawn(actor);
    assert(Near(sample(0.f).Contrast, 2.f));
    auto saved = FWorldSerializer::Save(world);
    std::unique_ptr<UWorld> loaded(FWorldSerializer::Load(saved));
    assert(loaded && loaded->GetScene().Actors.size() == 3);
    auto* restored = dynamic_cast<APostProcessVolume*>(loaded->GetScene().Actors[0]);
    assert(restored && restored->bUnbound && restored->Settings.bOverride_Filters);
    assert(Near(restored->Settings.Filters.at(0).Weight, .8f));
    assert(!restored->Settings.bOverride_ExposureBiasEV && Near(restored->Settings.GetExposureBiasEV(), 4.f));
    assert(saved.find("ExposureBiasEV = 4") != std::string::npos);
    restored->Settings.bOverride_ExposureBiasEV = true;
    assert(Near(restored->Settings.GetExposureBiasEV(), 4.f));
    restored->Settings.bOverride_ExposureBiasEV = false;
    assert(saved.find("\nExposureBiasEV = 0\n") != std::string::npos);
    auto* restoredComponent = loaded->GetScene().Actors[2]->FindComponent<UPostProcessComponent>();
    assert(restoredComponent && dynamic_cast<UBoxComponent*>(restoredComponent->attachParent));
    UWorld tied;
    auto* small = new APostProcessVolume(); small->name = "small"; small->HalfExtents = glm::vec3(1.f);
    small->Settings.bOverride_Contrast = true; small->Settings.Contrast = 3.f; tied.Spawn(small);
    auto* large = new APostProcessVolume(); large->name = "large"; large->HalfExtents = glm::vec3(3.f);
    large->Settings.bOverride_Contrast = true; large->Settings.Contrast = 2.f; tied.Spawn(large);
    auto* unbound = new APostProcessVolume(); unbound->name = "unbound"; unbound->bUnbound = true;
    unbound->Settings.bOverride_Contrast = true; unbound->Settings.Contrast = 4.f; tied.Spawn(unbound);
    assert(Near(BlendPostProcessVolumes(tied, glm::vec3(0.f), 0.f).Contrast, 3.f));
    UWorld edge;
    auto* edgeVol = new APostProcessVolume(); edgeVol->BlendRadius = .5f;
    edgeVol->Settings.bOverride_ExposureMethod = true; edgeVol->Settings.ExposureMethod = EExposureMethod::AutoHistogram;
    edgeVol->Settings.bOverride_bFXAA = true; edgeVol->Settings.bFXAA = true;
    edgeVol->Settings.bOverride_Saturation = true; edgeVol->Settings.Saturation = 0.f;
    edge.Spawn(edgeVol);
    auto insideEdge = edge.ResolvePostProcessSettings({1.25f, 0.f, 0.f}, 0.f);
    auto beyondEdge = edge.ResolvePostProcessSettings({1.51f, 0.f, 0.f}, 0.f);
    assert(insideEdge.ExposureMethod == EExposureMethod::AutoHistogram && insideEdge.bFXAA && Near(insideEdge.Saturation, 0.f));
    assert(beyondEdge.ExposureMethod == EExposureMethod::Manual && !beyondEdge.bFXAA && Near(beyondEdge.Saturation, 1.f));
    edgeVol->BlendRadius = 2.f;
    auto smallWeight = edge.ResolvePostProcessSettings({2.99f, 0.f, 0.f}, 0.f);
    assert(smallWeight.ExposureMethod == EExposureMethod::AutoHistogram && smallWeight.bFXAA);
    UWorld sphereWorld;
    auto* sphereActor = new AActor(); auto* sphere = new USphereComponent(); sphere->radius = 1.f;
    sphereActor->SetPhysics(sphere); sphereActor->SetActorScale({1.f, 1.f, 3.f});
    auto& spherePP = sphereActor->AddComponent<UPostProcessComponent>(); spherePP.AttachTo(sphere);
    spherePP.bUnbound = false; spherePP.BlendRadius = 1.f;
    spherePP.Settings.bOverride_Contrast = true; spherePP.Settings.Contrast = 2.f; sphereWorld.Spawn(sphereActor);
    assert(Near(sphereWorld.ResolvePostProcessSettings({1.5f, 0.f, 0.f}, 0.f).Contrast, 1.5f));
    assert(Near(sphereWorld.ResolvePostProcessSettings({2.1f, 0.f, 0.f}, 0.f).Contrast, 1.f));
    UWorld meshWorld; auto* meshActor = new AActor(); auto* mesh = new UMeshComponent();
    mesh->mesh = UMesh::Resolve("Cube 1 1 1"); assert(mesh->mesh); meshActor->SetMesh(mesh);
    auto& meshPP = meshActor->AddComponent<UPostProcessComponent>(); meshPP.AttachTo(mesh); meshPP.bUnbound = false;
    meshPP.BlendRadius = 2.f; meshPP.Settings.bOverride_Contrast = true; meshPP.Settings.Contrast = 3.f; meshWorld.Spawn(meshActor);
    assert(Near(meshWorld.ResolvePostProcessSettings({0.f, 0.f, 0.f}, 0.f).Contrast, 3.f));
    assert(Near(meshWorld.ResolvePostProcessSettings({2.f, 0.f, 0.f}, 0.f).Contrast, 3.f));
    assert(Near(meshWorld.ResolvePostProcessSettings({3.f, 0.f, 0.f}, 0.f).Contrast, 3.f));
    assert(Near(meshWorld.ResolvePostProcessSettings({4.f, 0.f, 0.f}, 0.f).Contrast, 1.f));
    UWorld noShape; auto* empty = new AActor(); auto& globalPP = empty->AddComponent<UPostProcessComponent>();
    globalPP.AttachTo(empty->RootComponent); globalPP.bUnbound = false; globalPP.Settings.bOverride_Contrast = true;
    globalPP.Settings.Contrast = 2.f; noShape.Spawn(empty);
    assert(Near(noShape.ResolvePostProcessSettings({100.f, 0.f, 0.f}, 0.f).Contrast, 2.f));
    UWorld dynamic;
    auto* dynamicActor = new AActor(); dynamic.Spawn(dynamicActor);
    assert(dynamic.PostProcessVolumes().empty());
    auto& attached = dynamicActor->AddComponent<UPostProcessComponent>();
    attached.bUnbound = true; attached.Settings.bOverride_Contrast = true; attached.Settings.Contrast = 3.f;
    assert(dynamic.PostProcessVolumes().size() == 1 && Near(dynamic.ResolvePostProcessSettings({}, 0.f).Contrast, 3.f));
    dynamic.GetScene().Actors.clear();
    assert(Near(dynamic.ResolvePostProcessSettings({}, 0.f).Contrast, 1.f));
    dynamic.GetScene().Actors.push_back(dynamicActor);
    assert(dynamic.Destroy(dynamicActor));
    assert(dynamic.PostProcessVolumes().empty() && Near(dynamic.ResolvePostProcessSettings({}, 0.f).Contrast, 1.f));
    UWorld tieRoundTrip;
    auto* firstActor = new AActor(); firstActor->name = "A"; tieRoundTrip.Spawn(firstActor);
    auto* secondActor = new APostProcessVolume(); secondActor->name = "B"; secondActor->bUnbound = true;
    secondActor->Settings.bOverride_Contrast = true; secondActor->Settings.Contrast = 2.f; tieRoundTrip.Spawn(secondActor);
    auto& later = firstActor->AddComponent<UPostProcessComponent>(); later.bUnbound = true;
    later.Settings.bOverride_Contrast = true; later.Settings.Contrast = 3.f;
    const float beforeTie = tieRoundTrip.ResolvePostProcessSettings({}, 0.f).Contrast;
    std::unique_ptr<UWorld> tieLoaded(FWorldSerializer::Load(FWorldSerializer::Save(tieRoundTrip)));
    assert(tieLoaded && Near(beforeTie, tieLoaded->ResolvePostProcessSettings({}, 0.f).Contrast));
    UWorld sheared;
    auto* parent = new AActor(); parent->SetActorScale({2.f, 1.f, 1.f}); sheared.Spawn(parent);
    auto* child = new APostProcessVolume(); child->SetActorRotation({0.f, 0.f, 45.f});
    child->RootComponent->AttachTo(parent->RootComponent); child->BlendRadius = 0.f;
    child->Settings.bOverride_Saturation = true; child->Settings.Saturation = 0.f; sheared.Spawn(child);
    glm::vec3 boundary = glm::vec3(child->RootComponent->GetWorldMatrix() * glm::vec4(1.f, -1.f, 0.f, 1.f));
    assert(Near(BlendPostProcessVolumes(sheared, boundary, 0.f).Saturation, 0.f));
    assert(Near(BlendPostProcessVolumes(sheared, boundary + glm::vec3(0.f, 0.f, 1.5f), 0.f).Saturation, 1.f));
    auto result = BlendPostProcessVolumes(*loaded, glm::vec3(0.f), 0.f);
    assert(Near(result.Saturation, .375f) && Near(result.Contrast, 2.f));
}
