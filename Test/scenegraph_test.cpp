// Current complete recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name scenegraph_test
// Prerequisite: Engine.sln Debug|Win32. Older direct compile examples follow.
// ---------------------------------------------------------------------------
// scenegraph_test.cpp — GL-free self-test for USceneComponent (P1).
//
// Verifies the scene-graph transform math, immediate propagation,
// and attach/detach. Each gate prints "[T#] ... -> PASS|FAIL".
//
// ---------------------------------------------------------------------------
#include "USceneComponent.h"
#include "UWorld.h"
#include "AActor.h"
#include "UBoxComponent.h"
#include "UMeshComponent.h"
#include "ALight.h"
#include "LightComponent.h"
#include "FArchive.h"
#include <glm/gtc/matrix_transform.hpp>
#include <cstdio>
#include <cmath>
#include <functional>
#include <stdexcept>

struct FDeferredProbe : USceneComponent {
    int updates = 0;
    uint8_t observed = RD_None;
    std::function<void()> onUpdate;
    void DoDeferredRenderUpdates() override {
        ++updates;
        observed = GetRenderDirtyFlags();
        USceneComponent::DoDeferredRenderUpdates();
        if (onUpdate) onUpdate();
    }
};

struct FDestroyOnTick : AActor {
    AActor* target = nullptr;
    FDestroyOnTick() { PrimaryActorTick.bCanEverTick = true; }
    void Tick(float) override { if (target) { GetWorld()->Destroy(target); target = nullptr; } }
};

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
static bool meq(const glm::mat4& a, const glm::mat4& b, float e = 1e-4f)
{
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        if (std::fabs(a[c][r] - b[c][r]) > e) return false;
    return true;
}

int main()
{
    // T1: identity transform -> identity world
    {
        USceneComponent c;
        ck("T1", "default transform world == identity", meq(c.GetWorldMatrix(), glm::mat4(1.0f)));
    }
    // T2: no parent -> world == relative
    {
        USceneComponent c;
        c.SetRelativeLocation(glm::vec3(3, -2, 5));
        ck("T2", "no parent: world == relative", meq(c.GetWorldMatrix(), c.GetRelativeMatrix()));
    }
    // T3: parent T=(10,0,0), child rel=(1,0,0) -> child world loc (11,0,0)
    {
        USceneComponent parent, child;
        parent.SetRelativeLocation(glm::vec3(10, 0, 0));
        child.SetRelativeLocation(glm::vec3(1, 0, 0));
        child.AttachTo(&parent);
        ck("T3", "child world loc == parent*rel (11,0,0)", veq(child.GetWorldLocation(), glm::vec3(11, 0, 0)));
    }
    // T4: move parent -> child world updates automatically
    {
        USceneComponent parent, child;
        child.SetRelativeLocation(glm::vec3(1, 0, 0));
        child.AttachTo(&parent);
        glm::vec3 before = child.GetWorldLocation();             // (1,0,0)
        parent.SetRelativeLocation(glm::vec3(0, 5, 0));
        glm::vec3 after = child.GetWorldLocation();              // (1,5,0)
        ck("T4", "parent move propagates to child", veq(before, glm::vec3(1, 0, 0)) && veq(after, glm::vec3(1, 5, 0)));
    }
    // T5: parent changes propagate immediately to children.
    {
        USceneComponent parent, child;
        child.AttachTo(&parent);
        child.GetWorldMatrix();
        parent.SetRelativeScale(glm::vec3(2, 2, 2));
        bool ok = veq(child.GetWorldLocation(), glm::vec3(0)) && // still origin
                  meq(child.GetWorldMatrix(), parent.GetWorldMatrix()); // child rel identity -> equals parent
        ck("T5", "parent update propagates to child", ok);
    }
    // T6: setter updates parent and child once; reads do not recompute.
    {
        USceneComponent parent, child;
        child.AttachTo(&parent);
        long before = USceneComponent::s_recomputeCount;
        parent.SetRelativeLocation(glm::vec3(1, 2, 3));
        long afterSetter = USceneComponent::s_recomputeCount;
        parent.GetWorldMatrix(); child.GetWorldMatrix(); child.GetWorldLocation();
        ck("T6", "setter recomputes parent and child; getters do not", afterSetter - before == 2 && USceneComponent::s_recomputeCount == afterSetter);
        ck("T11", "child world matrix is updated immediately", veq(glm::vec3(child.GetWorldMatrix()[3]), glm::vec3(1, 2, 3)));
    }
    // T7: 3-level chain composition
    {
        USceneComponent a, b, c;
        a.SetRelativeLocation(glm::vec3(1, 0, 0));
        b.SetRelativeLocation(glm::vec3(0, 2, 0));
        c.SetRelativeLocation(glm::vec3(0, 0, 3));
        b.AttachTo(&a); c.AttachTo(&b);
        glm::mat4 expect = a.GetRelativeMatrix() * b.GetRelativeMatrix() * c.GetRelativeMatrix();
        ck("T7", "3-level world == Ma*Mb*Mc", meq(c.GetWorldMatrix(), expect) && veq(c.GetWorldLocation(), glm::vec3(1, 2, 3)));
    }
    // T8: AttachTo registers child + sets parent
    {
        USceneComponent parent, child;
        child.AttachTo(&parent);
        bool ok = child.attachParent == &parent &&
                  parent.children.size() == 1 && parent.children[0] == &child;
        ck("T8", "AttachTo wires attachParent + children", ok);
    }
    // T9: Detach clears the relationship
    {
        USceneComponent parent, child;
        child.AttachTo(&parent);
        child.Detach();
        ck("T9", "Detach clears parent + child list", child.attachParent == nullptr && parent.children.empty());
    }
    // T10: SetRelativeLocation immediately updates the world matrix.
    {
        USceneComponent c;
        c.GetWorldMatrix();
        c.SetRelativeLocation(glm::vec3(7, 8, 9));
        ck("T10", "SetRelativeLocation updates the world matrix", veq(c.GetWorldLocation(), glm::vec3(7, 8, 9)));
    }

    {
        UWorld world;
        auto* first = new AActor(); auto* second = new AActor();
        world.Spawn(first); world.Spawn(second);
        first->RootComponent->MarkRenderTransformDirty();
        second->RootComponent->MarkRenderStateDirty();
        second->RootComponent->MarkRenderTransformDirty();
        world.Destroy(first);
        world.SendAllEndOfFrameUpdates();
        ck("T12", "destroyed dirty component removed while survivor is processed",
           world.LastEndOfFrameStats().renderStateUpdates == 1 && world.LastEndOfFrameStats().transformUpdates == 0 && second->RootComponent->GetRenderDirtyFlags() == RD_None);
    }
    {
        UWorld world;
        auto* first = new AActor(); auto* second = new AActor();
        auto& probe = first->AddComponent<FDeferredProbe>();
        auto& doomed = second->AddComponent<FDeferredProbe>();
        world.Spawn(first); world.Spawn(second);
        probe.MarkRenderStateDirty(); doomed.MarkRenderStateDirty();
        probe.onUpdate = [&] {
            if (probe.updates == 1) { world.Destroy(second); probe.MarkRenderDynamicDataDirty(); }
        };
        world.SendAllEndOfFrameUpdates();
        const bool deferredAgain = probe.updates == 1 && (probe.observed & RD_RenderState) && (probe.GetRenderDirtyFlags() & RD_DynamicData);
        world.SendAllEndOfFrameUpdates();
        ck("T13", "processing observes dirty flags, tolerates destruction and queues new work", deferredAgain && probe.updates == 2 && (probe.observed & RD_DynamicData) && probe.GetRenderDirtyFlags() == RD_None);
    }
    {
        UWorld world;
        auto* destroyer = new FDestroyOnTick(); auto* victim = new AActor();
        victim->SetActorLocation(glm::vec3(3, 0, 0));
        destroyer->target = victim;
        world.Spawn(destroyer); world.Spawn(victim);
        world.BeginPlay(); world.Tick(.1f); world.SendAllEndOfFrameUpdates();
        ck("T14", "tick-time actor destruction removes pre-spawn dirty entry", world.LastEndOfFrameStats().transformUpdates == 0);
        world.EndPlay();
    }
    {
        UWorld world;
        auto* actor = new AActor();
        auto& probe = actor->AddComponent<FDeferredProbe>();
        world.Spawn(actor);
        probe.MarkRenderStateDirty();
        probe.onUpdate = [] { throw std::runtime_error("deferred update"); };
        bool caught = false;
        try { world.SendAllEndOfFrameUpdates(); } catch (const std::runtime_error&) { caught = true; }
        world.Destroy(actor);
        ck("T15", "exception unwinding clears processing pointers", caught);
    }
    {
        AActor actor;
        auto* originalRoot = actor.GetRootComponent();
        auto& child = actor.AddComponent<USceneComponent>();
        child.AttachTo(originalRoot);
        auto* box = new UBoxComponent();
        actor.SetPhysics(box);
        box->SetRelativeLocation({2, 3, 4});
        box->SetRelativeScale({2, 1, 1});
        glm::vec3 lo, hi; box->GetWorldBounds(lo, hi);
        ck("T16", "collider promotion transfers children and applies world scale",
           actor.GetRootComponent() == box && child.attachParent == box &&
           veq(lo, {1, 2.5f, 3.5f}) && veq(hi, {3, 3.5f, 4.5f}));
        auto& other = actor.AddComponent<UBoxComponent>();
        other.AttachTo(box); other.bSimulate = true;
        ck("T17", "non-root collider remains static", other.IsStatic());
    }
    {
        AActor actor;
        auto* a = new UMeshComponent(); a->name = "DefaultSceneRoot";
        actor.SetMesh(a); actor.SetRootComponent(a); actor.SetMesh(a);
        const bool same = actor.RootComponent == a && !a->attachParent;
        auto* b = new UMeshComponent(); actor.SetMesh(b);
        const bool replaced = actor.RootComponent == b && actor.mesh == b && !b->attachParent;
        actor.SetMesh(nullptr);
        FSaveArchive actorArchive; actor.Serialize(actorArchive);
        ck("B-B1", "mesh root supports same pointer, replacement and removal", same && replaced &&
           actor.RootComponent && !actor.mesh && actor.Components().size() == 1 && veq(actor.GetActorLocation(), glm::vec3(0)));

        ALight light;
        auto* first = new LightComponent(); first->name = "DefaultSceneRoot";
        light.SetLightComponent(first); light.SetRootComponent(first); light.SetLightComponent(first);
        const bool sameLight = light.RootComponent == first && !first->attachParent;
        auto* second = new LightComponent(); light.SetLightComponent(second);
        const bool replacedLight = light.RootComponent == second && light.lightComp == second && !second->attachParent;
        light.SetLightComponent(nullptr);
        FSaveArchive lightArchive; light.Serialize(lightArchive);
        ck("B-B1", "light root supports same pointer, replacement and removal", sameLight && replacedLight &&
           light.RootComponent && !light.lightComp && light.Components().size() == 1);
        ALight namedLight;
        auto* named = new LightComponent(); named->name = "DefaultSceneRoot";
        namedLight.SetLightComponent(named); namedLight.SetRootComponent(named);
        auto* scene = new USceneComponent(); scene->name = "OtherRoot";
        namedLight.SetRootComponent(scene);
        ck("B-B1", "named light alias survives root replacement", namedLight.lightComp == named &&
           named->GetOwner() == &namedLight && named->attachParent == scene);
    }
    {
        UWorld world;
        auto* actorA = new AActor(); auto* actorB = new AActor();
        auto& a = actorA->AddComponent<FDeferredProbe>();
        auto& b = actorB->AddComponent<FDeferredProbe>();
        world.Spawn(actorA); world.Spawn(actorB);
        a.MarkRenderDynamicDataDirty(); b.MarkRenderDynamicDataDirty();
        b.onUpdate = [&] { world.Destroy(actorA); };
        world.SendAllEndOfFrameUpdates();
        ck("S1", "later callback destroys an already processed actor", b.updates == 1);
    }
    {
        UWorld world;
        auto* actorA = new AActor(); auto* actorB = new AActor();
        auto& a = actorA->AddComponent<FDeferredProbe>();
        auto& b = actorB->AddComponent<FDeferredProbe>();
        world.Spawn(actorA); world.Spawn(actorB);
        a.MarkRenderDynamicDataDirty(); b.MarkRenderTransformDirty();
        a.onUpdate = [&] { b.MarkRenderStateDirty(); };
        world.SendAllEndOfFrameUpdates();
        const bool first = b.updates == 1 && b.observed == RD_Transform &&
            world.LastEndOfFrameStats().transformUpdates == 1 && world.LastEndOfFrameStats().renderStateUpdates == 0;
        world.SendAllEndOfFrameUpdates();
        const bool second = b.updates == 2 && b.observed == RD_RenderState && world.LastEndOfFrameStats().renderStateUpdates == 1;
        world.SendAllEndOfFrameUpdates();
        ck("S2", "later component receives newly marked state only next frame", first && second && b.updates == 2);
    }
    std::printf("=== scenegraph: %d passed, %d failed ===\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
