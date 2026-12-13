// Current complete recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name serialize_test
// Prerequisite: Engine.sln Debug|Win32. Older direct compile examples follow.
// ---------------------------------------------------------------------------
// serialize_test.cpp — GL-free self-test for the P2 serialization core.
//
// Verifies FArchive Save/Load round-trips (Material, USceneComponent, AActor),
// the TypeName/Serialize contract, and the TypeName->instance factories.
//
// Build (msys2 ucrt64):
//   g++ -std=c++17 -I include -I Engine/World -I Engine/Mesh \
//       -I Engine/Serialization \
//       Test/serialize_test.cpp Engine/Serialization/FArchive.cpp \
//       Engine/Mesh/Material.cpp Engine/World/UActorComponent.cpp \
//       Engine/World/USceneComponent.cpp Engine/World/AActor.cpp -o serialize_test && ./serialize_test
// ---------------------------------------------------------------------------
#include "FArchive.h"
#include "Material.h"
#include "MaterialShading.h"
#include "USceneComponent.h"
#include "AActor.h"
#include <cstdio>
#include <cmath>

static int g_pass = 0, g_fail = 0;
static void ck(const char* t, const char* w, bool ok)
{
    std::printf("[%s] %s -> %s\n", t, w, ok ? "PASS" : "FAIL");
    ok ? ++g_pass : ++g_fail;
}
static bool veq(const glm::vec3& a, const glm::vec3& b, float e = 1e-4f)
{
    return std::fabs(a.x - b.x) < e && std::fabs(a.y - b.y) < e && std::fabs(a.z - b.z) < e;
}

int main()
{
    // T1: Material round-trip
    {
        Material m;
        m.baseColor = {0.8f, 0.3f, 0.3f}; m.metallic = 0.2f; m.specular = 0.75f; m.ao = 0.7f;
        m.roughness = 0.4f; m.microOcclusion = 0.6f; m.emissive = {0.2f, 0.0f, 0.0f};
        m.blendMode = EMaterialBlendMode::Translucent;
        m.opacity = 0.25f;
        m.refraction = 1.33f;
        m.transmittanceColor = {0.8f, 0.6f, 0.4f};
        m.transmittanceDistance = 2.5f;
        m.castRayTracedShadows = false;
        FSaveArchive sa; m.Serialize(sa);
        Material n; FLoadArchive la(sa.str()); n.Serialize(la);
        ck("T1", "Material round-trip",
           veq(n.baseColor, m.baseColor) && n.metallic == m.metallic && n.specular == m.specular && n.ao == m.ao &&
           n.roughness == m.roughness && n.microOcclusion == m.microOcclusion && veq(n.emissive, m.emissive) &&
           n.blendMode == EMaterialBlendMode::Translucent && std::fabs(n.opacity - 0.25f) < 1e-4f &&
           std::fabs(n.refraction - 1.33f) < 1e-4f && veq(n.transmittanceColor, {0.8f, 0.6f, 0.4f}) &&
           std::fabs(n.transmittanceDistance - 2.5f) < 1e-4f && !n.castRayTracedShadows &&
           sa.str().find("blendMode = Translucent") != std::string::npos);
    }
    {
        Material m;
        m.specular = 0.25f;
        FLoadArchive missing("roughness = 0.4\n"); m.Serialize(missing);
        ck("PBR", "missing specular restores default", m.specular == 0.5f && ToPhong(m).ks.x == 0.04f);
        FLoadArchive legacy("ks = 0.02 0.02 0.02\n"); m.Serialize(legacy);
        ck("PBR", "legacy dielectric ks", std::fabs(m.specular - 0.25f) < 1e-6f);
        FLoadArchive zero("ks = 0 0 0\n"); m.Serialize(zero);
        ck("PBR", "explicit zero ks", m.specular == 0.0f);
    }
    {
        Material glass;
        FLoadArchive implicit("blendMode = Translucent\nrefraction = 1.52\nroughness = 0.5\n");
        glass.Serialize(implicit);
        ck("PBR", "implicit legacy glass stays smooth", glass.rayTracedGlass && glass.roughness == 0.045f);
        FLoadArchive explicitGlass("rayTracedGlass = 1\nroughness = 0.6\n");
        glass.Serialize(explicitGlass);
        ck("PBR", "pre-Specular glass stays smooth", glass.rayTracedGlass && glass.roughness == 0.045f);
        glass.roughness = 0.6f;
        FSaveArchive save; glass.Serialize(save);
        FLoadArchive reload(save.str());
        Material frosted; frosted.Serialize(reload);
        ck("PBR", "frosted glass roundtrip", frosted.rayTracedGlass && frosted.roughness == 0.6f);
    }
    // T2: USceneComponent round-trip (name + transform)
    {
        USceneComponent a;
        a.name = "Comp"; a.SetRelativeLocation({1, 2, 3});
        a.SetRelativeRotation({10, 20, 30}); a.SetRelativeScale({2, 2, 2});
        FSaveArchive sa; a.Serialize(sa);
        USceneComponent b; FLoadArchive la(sa.str()); b.Serialize(la);
        ck("T2", "USceneComponent round-trip",
           b.name == "Comp" && veq(b.relLocation, {1, 2, 3}) &&
           veq(b.relRotation, {10, 20, 30}) && veq(b.relScale, {2, 2, 2}));
    }
    // T3: AActor round-trip (name + transform via accessors)
    {
        AActor a; a.name = "Hero";
        a.SetActorLocation({-2, 0, -7}); a.SetActorRotation({0, 45, 0}); a.SetActorScale({1.5f, 1.5f, 1.5f});
        FSaveArchive sa; a.Serialize(sa);
        AActor b; FLoadArchive la(sa.str()); b.Serialize(la);
        ck("T3", "AActor round-trip",
           b.name == "Hero" && veq(b.GetActorLocation(), {-2, 0, -7}) &&
           veq(b.GetActorRotation(), {0, 45, 0}) && veq(b.GetActorScale(), {1.5f, 1.5f, 1.5f}));
    }
    // T4: component factory creates by TypeName
    {
        UActorComponent* c = FComponentFactory::Create("Scene");
        bool ok = c && dynamic_cast<USceneComponent*>(c) && std::string(c->TypeName()) == "Scene";
        delete c;
        ck("T4", "FComponentFactory Create(\"Scene\")", ok);
    }
    // T5: actor factory creates by TypeName
    {
        AActor* a = FActorFactory::Create("Actor");
        bool ok = a && std::string(a->TypeName()) == "Actor";
        delete a;
        ck("T5", "FActorFactory Create(\"Actor\")", ok);
    }
    // T6: unknown type -> nullptr (robust)
    {
        ck("T6", "Create(unknown) -> nullptr",
           FComponentFactory::Create("Nope") == nullptr && FActorFactory::Create("Nope") == nullptr);
    }
    // T7: FLoadArchive robustness -- garbage block, comments, no crash
    {
        FLoadArchive la("# comment\n   \nrandom line without equals\nName = OK\n");
        std::string s = "default"; glm::vec3 v(9, 9, 9);
        la.Field("Name", s); la.Field("Missing", v);
        ck("T7", "robust parse (garbage skipped, missing kept)", s == "OK" && veq(v, {9, 9, 9}));
    }
    // T8: vec3 parse
    {
        FLoadArchive la("P = 1 2 3\n");
        glm::vec3 v(0); la.Field("P", v);
        ck("T8", "vec3 parse '1 2 3'", veq(v, {1, 2, 3}));
    }
    // T9: bool round-trip
    {
        bool b = true; FSaveArchive sa; sa.Field("flag", b);
        bool c = false; FLoadArchive la(sa.str()); la.Field("flag", c);
        ck("T9", "bool round-trip", c == true);
    }
    // T10: missing key leaves value untouched
    {
        FLoadArchive la("Other = 5\n");
        float f = 42.0f; la.Field("Absent", f);
        ck("T10", "missing key keeps default", std::fabs(f - 42.0f) < 1e-6f);
    }
    // T11: old material text retains the new opaque optical defaults.
    {
        Material material;
        FLoadArchive archive("kd = 0.1 0.2 0.3\nshininess = 8\n");
        material.Serialize(archive);
        ck("T11", "old material text keeps opaque optical defaults",
           material.blendMode == EMaterialBlendMode::Opaque && material.opacity == 1.0f &&
           std::fabs(material.refraction - 1.52f) < 1e-6f &&
           veq(material.transmittanceColor, {1.0f, 1.0f, 1.0f}) &&
           material.transmittanceDistance == 1.0f && material.castRayTracedShadows);
    }

    {
        const float rough[] = {0.045f, 0.3f, 0.5f, 1.0f};
        const float exponent[] = {985.6543f, 20.22222f, 6.0f, 1.0f};
        bool ok = true;
        for (int r = 0; r < 4; ++r) for (int metal = 0; metal < 2; ++metal) {
            Material m; m.baseColor = {0.8f, 0.4f, 0.2f}; m.metallic = float(metal); m.roughness = rough[r]; m.ao = 0.5f; m.microOcclusion = 0.25f;
            const auto p = ToPhong(m);
            const glm::vec3 f0 = metal ? m.baseColor : glm::vec3(0.04f);
            ok &= veq(p.kd, metal ? glm::vec3(0) : m.baseColor) && veq(p.ks, f0) &&
                std::fabs(p.shininess - exponent[r]) < 0.002f && veq(p.ka, p.kd * 0.5f) &&
                veq(p.km, f0 * ((1.0f - rough[r]) * (1.0f - rough[r]))) && p.microOcclusion == 0.25f;
        }
        ck("PBR", "ToPhong table", ok);
    }
    {
        Material diffuse, metal, mirror;
        FromPhong(diffuse, {0.2f,0.4f,0.6f}, glm::vec3(0.4f), 48.0f);
        FromPhong(metal, glm::vec3(0.1f), {0.8f,0.4f,0.2f}, 48.0f);
        FromPhong(mirror, glm::vec3(0.1f), glm::vec3(0.0f), 48.0f, glm::vec3(0.8f));
        ck("PBR", "FromPhong diffuse, metal, mirror", diffuse.specular == 1 && metal.specular == 0.5f && mirror.specular == 0.5f &&
            diffuse.metallic == 0 && veq(diffuse.baseColor, {0.2f,0.4f,0.6f}) &&
            std::fabs(diffuse.roughness - 0.2f) < 1e-5f && metal.metallic == 1 && veq(metal.baseColor, {0.8f,0.4f,0.2f}) &&
            mirror.metallic == 1 && veq(mirror.baseColor, glm::vec3(0.8f)) && std::fabs(mirror.roughness - 0.05f) < 1e-5f);
        Material legacy; FLoadArchive old("kd = 0.1 0.2 0.3\nks = 0.1 0.1 0.1\nshininess = 48\n"); legacy.Serialize(old);
        FSaveArchive saved; legacy.Serialize(saved); Material again; FLoadArchive read(saved.str()); again.Serialize(read);
        ck("PBR", "legacy load and new save", again.specular == 1 && veq(again.baseColor, {0.1f,0.2f,0.3f}) && std::fabs(again.roughness - 0.2f) < 1e-5f &&
            saved.str().find("baseColor =") != std::string::npos && saved.str().find("kd =") == std::string::npos && saved.str().find("shininess =") == std::string::npos);
    }

    std::printf("=== serialize: %d passed, %d failed ===\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
