// Current complete recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name world_serialize_test
// Prerequisite: Engine.sln Debug|Win32. Older direct compile examples follow.
// ---------------------------------------------------------------------------
// world_serialize_test.cpp — GL-free self-test for P6 .world save/load.
//
// Build (msys2 ucrt64):
//   g++ -std=c++17 -I include -I Engine/Serialization -I Engine/World \
//       -I Engine/Core -I Engine/Light -I Engine/Mesh -I Engine/Physics \
//       -I Engine/RayTracing -I Engine/Acceleration \
//       Test/world_serialize_test.cpp Engine/Serialization/FWorldSerializer.cpp \
//       Engine/Serialization/FArchive.cpp Engine/World/UWorld.cpp \
//       Engine/World/UActorComponent.cpp Engine/World/AActor.cpp Engine/World/USceneComponent.cpp \
//       Engine/World/ACamera.cpp Engine/Core/UScene.cpp \
//       Engine/Core/UPostProcessFilter.cpp Engine/Mesh/UMesh.cpp \
//       Engine/Mesh/UMeshComponent.cpp Engine/Mesh/Material.cpp \
//       Engine/Acceleration/BVH.cpp Engine/Light/ALight.cpp \
//       Engine/Light/LightComponent.cpp Engine/Light/PointLightComponent.cpp \
//       Engine/Light/EnvironmentLightComponent.cpp Engine/Physics/UPhysicsWorld.cpp \
//       Engine/Physics/UPrimitiveComponent.cpp Engine/Physics/USphereComponent.cpp \
//       Engine/Physics/UBoxComponent.cpp -o world_serialize_test && ./world_serialize_test
// ---------------------------------------------------------------------------
#include "FWorldSerializer.h"
#include "UWorld.h"
#include "UScene.h"
#include "ACamera.h"
#include "AActor.h"
#include "UMeshComponent.h"
#include "UMesh.h"
#include "ALight.h"
#include "PointLightComponent.h"
#include "UBoxComponent.h"
#include <cstdio>
#include <cmath>
#include <string>

static int g_pass = 0, g_fail = 0;
static void ck(const char* t, const char* w, bool ok)
{
    std::printf("[%s] %s -> %s\n", t, w, ok ? "PASS" : "FAIL");
    ok ? ++g_pass : ++g_fail;
}
static bool veq(const glm::vec3& a, const glm::vec3& b, float e = 1e-3f)
{
    return std::fabs(a.x-b.x)<e && std::fabs(a.y-b.y)<e && std::fabs(a.z-b.z)<e;
}

static UWorld* buildWorld()
{
    UWorld* w = new UWorld();
    w->GetScene().renderOverrides.shadingModel = 1; // Gouraud
    ACamera& cam = w->GetCamera();
    cam.eye = {0,2,8}; cam.yaw = 10; cam.pitch = -5; cam.fov = 60;

    AActor* s = new AActor(); s->name = "Sphere1"; s->SetActorLocation({-2,0,-7});
    UMeshComponent* mc = new UMeshComponent();
    mc->name = "Mesh0"; mc->meshRef = "Sphere 2 32 16";
    mc->hasMaterialOverride = true; mc->materialOverride.baseColor = {0.2f,0.7f,0.9f};
    mc->materialOverride.specular = 0.75f;
    s->SetMesh(mc);
    w->Spawn(s);

    ALight* L = new ALight(new PointLightComponent({1,1,1}, {1,1,1}));
    L->name = "Sun"; L->SetActorLocation({-4,4,-3});
    L->lightComp->name = "Light";
    w->Spawn(L);
    return w;
}

int main()
{
    {
        UWorld input;
        auto& pp = input.PostProcessSettings;
        pp.SetExposureBiasEV(1.25f);
        pp.Contrast = 1.3f; pp.Saturation = 0.3f; pp.VignetteIntensity = 0.6f;
        pp.bOverride_Contrast = true; pp.bOverride_Filters = true;
        FPostProcessFilterSettings filter; filter.Type = EPostProcessFilter::GaussianBlur;
        filter.Location = EPostProcessLocation::AfterTonemap; filter.Weight = 0.4f; filter.Params = 3;
        pp.Filters.push_back(filter);
        pp.Filters.push_back({EPostProcessFilter::Threshold, EPostProcessLocation::BeforeTonemap, .75f, .25f});
        UWorld* roundtrip = FWorldSerializer::Load(FWorldSerializer::Save(input));
        const auto& loaded = roundtrip->PostProcessSettings;
        ck("postprocess", "partial overrides and filter round trip", loaded.HasExposureBiasEV() && loaded.bOverride_ExposureBiasEV &&
           loaded.GetExposureBiasEV() == 1.25f && loaded.Contrast == 1.3f && loaded.Saturation == 0.3f &&
           loaded.VignetteIntensity == 0.6f && loaded.bOverride_Contrast && !loaded.bOverride_Saturation &&
           loaded.bOverride_Filters && loaded.Filters.size() == 2 &&
           loaded.Filters[1].Type == EPostProcessFilter::Threshold && loaded.Filters[1].Location == EPostProcessLocation::BeforeTonemap &&
           loaded.Filters[1].Weight == .75f && loaded.Filters[1].Params == .25f && loaded.Filters[0].Type == filter.Type &&
           loaded.Filters[0].Location == filter.Location && loaded.Filters[0].Weight == filter.Weight && loaded.Filters[0].Params == 3);
        delete roundtrip;
        UWorld* legacy = FWorldSerializer::Load("WorldFormat = 3\n[World]\n");
        ck("postprocess", "missing section uses defaults", !legacy->PostProcessSettings.HasExposureBiasEV() &&
           legacy->PostProcessSettings.Contrast == 1.0f && legacy->PostProcessSettings.Saturation == 1.0f &&
           legacy->PostProcessSettings.VignetteRadius == 0.75f && legacy->PostProcessSettings.Filters.empty());
        delete legacy;
        UWorld* flagOnly = FWorldSerializer::Load("WorldFormat = 3\n[PostProcess]\nbOverride_ExposureBiasEV = 1\n");
        ck("postprocess", "override flag is sole exposure presence marker", flagOnly->PostProcessSettings.HasExposureBiasEV() &&
           flagOnly->PostProcessSettings.GetExposureBiasEV() == 0.0f);
        delete flagOnly;
    }
    UWorld* w  = buildWorld();
    std::string text = FWorldSerializer::Save(*w);
    UWorld* w2 = FWorldSerializer::Load(text);
    UScene& sc = w2->GetScene();

    ck("T1", "actor count == 2", sc.Actors.size() == 2);

    AActor* s = sc.Actors.size() > 0 ? sc.Actors[0] : nullptr;
    ck("T2", "actor[0] name + location",
       s && s->name == "Sphere1" && veq(s->GetActorLocation(), {-2,0,-7}));

    ck("T3", "mesh resolved from ref (Sphere 868 tris)",
       s && s->mesh && s->mesh->mesh && s->mesh->mesh->triangleCount() == 868 &&
       s->mesh->meshRef == "Sphere 2 32 16");

    ck("T4", "material override base color and specular preserved",
       s && s->mesh && s->mesh->hasMaterialOverride && s->mesh->materialOverride.specular == 0.75f &&
       veq(s->mesh->materialOverride.baseColor, {0.2f,0.7f,0.9f}));

    ALight* L = sc.Actors.size() > 1 ? dynamic_cast<ALight*>(sc.Actors[1]) : nullptr;
    ck("T5", "light actor: lightComp wired + world pos",
       L && L->name == "Sun" && L->lightComp && veq(L->lightComp->GetWorldLocation(), {-4,4,-3}));

    ACamera& cam = w2->GetCamera();
    ck("T6", "camera fields round-trip",
       veq(cam.eye, {0,2,8}) && std::fabs(cam.yaw-10)<1e-3f && std::fabs(cam.pitch+5)<1e-3f && std::fabs(cam.fov-60)<1e-3f);

    ck("T7", "world ShadingModel round-trip", sc.renderOverrides.shadingModel == 1);

    std::string text2 = FWorldSerializer::Save(*w2);
    ck("T8", "save->load->save is identical", text == text2);
    sc.renderOverrides.shadingModel = 3;
    UWorld* pbr = FWorldSerializer::Load(FWorldSerializer::Save(*w2));
    ck("PBR", "world PBR override round-trip", pbr && pbr->GetScene().renderOverrides.shadingModel == 3);
    delete pbr;
    sc.renderOverrides.shadingModel = 1;
    ck("shadow", "missing Shadows defaults on and disabled value round-trips", [&] {
        const bool defaultOn=!sc.renderOverrides.shadows.has_value();
        sc.renderOverrides.shadows=false;
        UWorld* disabled=FWorldSerializer::Load(FWorldSerializer::Save(*w2));
        const bool saved=disabled && disabled->GetScene().renderOverrides.shadows == false;
        delete disabled;
        const auto key=text.find("Shadows = ");
        std::string legacy=text;
        if (key!=std::string::npos) legacy.erase(key,legacy.find('\n',key)-key+1);
        UWorld* missing=FWorldSerializer::Load(legacy);
        const bool fallback=missing && !missing->GetScene().renderOverrides.shadows.has_value();
        delete missing; sc.renderOverrides.shadows.reset();
        return defaultOn && saved && fallback;
    }());

    ck("T9", "light component type is PointLight", L && L->lightComp && std::string(L->lightComp->TypeName()) == "PointLight");

    ck("T10", "mesh component name + attached to root",
       s && s->mesh && s->mesh->name == "Mesh0" && s->mesh->attachParent == s->RootComponent);

    {
        UWorld hierarchy;
        auto* parent = new AActor(); parent->name = "Parent";
        auto* collider = new UBoxComponent(); parent->SetPhysics(collider);
        auto* nested = new USceneComponent(); parent->AdoptComponent(nested);
        nested->SetRelativeLocation({1, 2, 3}); nested->AttachTo(parent->RootComponent);
        auto* child = new AActor(); child->name = "Child";
        child->RootComponent->AttachTo(nested);
        hierarchy.Spawn(parent); hierarchy.Spawn(child);
        UWorld* loaded = FWorldSerializer::Load(FWorldSerializer::Save(hierarchy));
        auto* restoredParent = loaded->GetScene().Actors[0];
        auto* restoredChild = loaded->GetScene().Actors[1];
        ck("T11", "root collider and cross-actor component attachment survive save/load",
           restoredParent->physics == restoredParent->RootComponent &&
           restoredChild->RootComponent->attachParent &&
           restoredChild->RootComponent->attachParent != restoredParent->RootComponent &&
           veq(restoredChild->GetActorLocation(), {1, 2, 3}));
        delete loaded;
    }

    // robustness: garbage text must not crash
    UWorld* bad = FWorldSerializer::Load("garbage\n[Actor]\nType = Nope\n###\n");
    bool robust = (bad != nullptr);
    delete bad;
    ck("T-rob", "garbage load no crash", robust);

    std::printf("=== world_serialize: %d passed, %d failed ===\n", g_pass, g_fail);
    delete w; delete w2;
    return g_fail == 0 ? 0 : 1;
}
