// Run: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name FSceneTest
#include "FScene.h"
#include "FPrimitiveSceneProxy.h"
#include "FRenderScene.h"
#include "UWorld.h"
#include "AActor.h"
#include "UMeshComponent.h"
#include "UMesh.h"
#include <cstdio>
#include <memory>
#include <cmath>

static bool same(const glm::mat4& a, const glm::mat4& b) {
    for (int c=0;c<4;++c) for (int r=0;r<4;++r) if (std::abs(a[c][r]-b[c][r]) > 0.0001f) return false;
    return true;
}
int main() {
    int failures=0, checks=0;
    auto check=[&](bool value, const char* name) { ++checks; if (!value) ++failures; std::printf("%s: %s\n",name,value?"PASS":"FAIL"); };
    auto mesh=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(1)));
    auto replacement=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(2)));
    FScene scene; UWorld world;
    auto make=[&](float x, Material* material=nullptr) {
        auto* actor=new AActor; auto* component=new UMeshComponent; component->mesh=mesh.get(); component->sharedMaterial=material;
        actor->SetMesh(component); actor->SetActorLocation(glm::vec3(x,0,0)); world.Spawn(actor); return actor;
    };
    Material shared, other;
    auto* a=make(1,&shared); auto* b=make(2,&other); auto* c=make(3,&shared);
    world.SetRenderScene(&scene); world.SendAllEndOfFrameUpdates();
    world.Destroy(b);
    auto index=[](AActor* a) { return a->mesh->SceneProxy->GetPrimitiveSceneInfo()->PackedIndex; };
    check(index(a)==0 && index(c)==1 && same(scene.PrimitiveTransforms[index(a)],a->mesh->GetWorldMatrix()) && same(scene.PrimitiveTransforms[index(c)],c->mesh->GetWorldMatrix()),"a swap remove");
    auto before=scene.Stats(); for(int i=0;i<3;++i) world.SendAllEndOfFrameUpdates(); auto after=scene.Stats();
    check(after.adds==before.adds && after.removes==before.removes && after.transformUpdates==before.transformUpdates,"b idle");
    auto old=scene.PrimitiveTransforms[index(a)]; before=scene.Stats(); a->SetActorLocation(glm::vec3(8,0,0)); world.SendAllEndOfFrameUpdates(); after=scene.Stats();
    check(after.transformUpdates==before.transformUpdates+1 && after.renderStateRecreates==before.renderStateRecreates && same(scene.PrevPrimitiveTransforms[index(a)],old),"c transform");
    before=scene.Stats(); a->mesh->mesh = replacement.get(); a->mesh->MarkRenderStateDirty(); world.SendAllEndOfFrameUpdates(); after=scene.Stats();
    check(after.renderStateRecreates==before.renderStateRecreates+1 && static_cast<FMeshSceneProxy*>(a->mesh->SceneProxy)->Snapshot.mesh == replacement.get(),"d state");
    auto* d=make(4,&other); world.SendAllEndOfFrameUpdates(); before=scene.Stats(); shared.MarkRuntimeDirty(); world.SendAllEndOfFrameUpdates(); after=scene.Stats();
    check(after.renderStateRecreates==before.renderStateRecreates+2,"e shared material");
    auto* e=make(5); world.Destroy(c); world.Destroy(d); auto* f=make(6); world.SendAllEndOfFrameUpdates();
    bool valid=true; for(auto* actor : {a,e,f}) { int i=index(actor); valid=valid && i>=0 && same(scene.PrimitiveTransforms[i],actor->mesh->GetWorldMatrix()); }
    check(valid && scene.Proxies.size()==3,"f mixed spawn destroy");
    e->mesh->hasMaterialOverride = true;
    e->mesh->MarkRenderStateDirty(); world.SendAllEndOfFrameUpdates();
    before=scene.Stats();
    e->mesh->materialOverride.texWidth=1; e->mesh->materialOverride.texHeight=1;
    e->mesh->materialOverride.texChannels=3; e->mesh->materialOverride.texData={255,0,0};
    e->mesh->materialOverride.MarkRuntimeDirty(); world.SendAllEndOfFrameUpdates(); after=scene.Stats();
    const auto* updated=static_cast<FMeshSceneProxy*>(e->mesh->SceneProxy);
    check(after.renderStateRecreates==before.renderStateRecreates+1 && updated->Snapshot.materialOverride &&
          updated->Snapshot.materialOverride->source != &e->mesh->materialOverride &&
          updated->Snapshot.materialOverride->source->texData == std::vector<unsigned char>({255,0,0}),
          "g live override revision refreshes render-owned texture snapshot");
    a->mesh->SetVisible(false);
    a->mesh->MarkRenderStateDirty(); world.SendAllEndOfFrameUpdates();
    check(!a->mesh->SceneProxy && scene.Proxies.size()==2,"h hidden mesh stays out of render scene");
    world.SetRenderScene(nullptr);
    check(ExtractRenderSceneGameThread(world, world.GetCamera(), nullptr, 0).meshes.size()==2,"i hidden mesh stays out of fallback extraction");
    a->mesh->SetVisible(true);
    check(ExtractRenderSceneGameThread(world, world.GetCamera(), nullptr, 0).meshes.size()==3,"j visible mesh returns to fallback extraction");
    std::printf("FSceneTest: %d/%d passed\n",checks-failures,checks); return failures ? 1 : 0;
}
