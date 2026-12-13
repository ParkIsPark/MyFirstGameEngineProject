// Run with Test/RunStandaloneTests.ps1 -Name LandscapeTest after building Engine.sln.
#include "ULandscapeComponent.h"
#include "BSplineBasis.h"
#include "UMesh.h"
#include "URay.h"
#include "FRaySceneCache.h"
#include "FRenderScene.h"
#include "FArchive.h"
#include "FWorldSerializer.h"
#include "EditorEngine.h"
#include "UWorld.h"
#include "UScene.h"
#include "AActor.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>
struct EditorAccess : EditorEngine { using EditorEngine::CloneActor; using EditorEngine::CopyWorld; };
struct FEditorDeletionTestAccess {
 static bool UndoRestores() {
   EditorEngine editor; editor.editorWorld_=new UWorld;
   auto* actor=new AActor; auto* landscape=new ULandscapeComponent; actor->SetMesh(landscape); editor.editorWorld_->Spawn(actor);
   landscape->SetHeight(2,2,3); editor.PushUndo(); landscape->SetHeight(2,2,8); editor.Undo();
   auto* undo=dynamic_cast<ULandscapeComponent*>(editor.editorWorld_->GetScene().Actors[0]->mesh);
   if(!undo || undo->Heights[18]!=3) return false;
   editor.Redo(); auto* redo=dynamic_cast<ULandscapeComponent*>(editor.editorWorld_->GetScene().Actors[0]->mesh);
   return redo && redo->Heights[18]==8;
 }
};
int main() {
 int failures=0; auto check=[&](bool ok,const char* label){if(!ok){std::printf("FAIL %s\n",label);++failures;}};
 ULandscapeComponent c; auto id=c.mesh->AssetId(), rev=c.mesh->GeometryRevision();
 for(const auto& v:c.mesh->vertices) check(v.normal==glm::vec3(0,1,0) && v.position.y==0,"flat");
 c.SetHeight(3,3,4); check(c.mesh->AssetId()==id && c.mesh->GeometryRevision()>rev,"identity revision");
 { ULandscapeComponent hit; glm::vec3 lo,hi; hit.GetWorldBounds(lo,hi); check(hi.y==0,"flat bounds");
   URay ray(glm::vec3(3,10,3),glm::vec3(0,-1,0)); float beforeT=100,afterT=100,u,v; int tri;
   hit.mesh->BuildBVH(); check(hit.intersect(ray,beforeT,tri,u,v),"CPU pick before edit");
   FRenderScene scene; FRenderMeshInstance instance; instance.mesh=hit.mesh; instance.objectIdentity=instance.componentIdentity=1; scene.meshes.push_back(instance);
   FRaySceneCache cache; cache.Prepare(scene); auto builds=cache.Stats().blasBuilds+cache.Stats().blasRebuilds;
   hit.SetHeight(3,3,5); hit.GetWorldBounds(lo,hi); check(hi.y>0,"edited bounds"); check(hit.intersect(ray,afterT,tri,u,v) && afterT<beforeT,"CPU pick after edit");
   cache.Prepare(scene); check(cache.Stats().blasBuilds+cache.Stats().blasRebuilds>builds,"BLAS rebuild after edit");
   auto& material=hit.mesh->material; material.bTessellation=true; material.displacementMagnitude=.1f; material.displacementPixels.width=2; material.displacementPixels.height=2; material.displacementPixels.channels=1; material.displacementPixels.data={0,255,255,0}; material.MarkRuntimeDirty();
   scene.meshes[0].materialOverride=ResolveRenderMaterial(material); FRaySceneCache displaced; check(displaced.Prepare(scene,true).valid && displaced.Stats().displacementBakes>0,"landscape displacement bake");
   auto bakes=displaced.Stats().displacementBakes; hit.SetHeight(3,3,6); displaced.Prepare(scene,true); check(displaced.Stats().displacementBakes>bakes,"displacement bake after edit"); }
 c.SetHeight(0,0,2); c.SetHeight(7,7,3); check(c.mesh->vertices.front().position.y==2 && c.mesh->vertices.back().position.y==3,"corners");
 c.Spacing=2; c.HeightScale=3; c.SamplesPerSpan=32; c.Rebuild();
 {int w=5*32+1, x=69,z=73; const auto& vs=c.mesh->vertices; const auto& n=vs[z*w+x].normal; float dx=(vs[z*w+x+1].position.y-vs[z*w+x-1].position.y)/(vs[z*w+x+1].position.x-vs[z*w+x-1].position.x); float dz=(vs[(z+1)*w+x].position.y-vs[(z-1)*w+x].position.y)/(vs[(z+1)*w+x].position.z-vs[(z-1)*w+x].position.z); check(glm::length(n-glm::normalize(glm::vec3(-dx,1,-dz)))<.003f,"normal finite difference"); }
 c.Resize(12,12); c.SetHeight(5,5,5); auto before=c.mesh->vertices; c.SetHeight(5,5,7); int w=9*32+1; for(int z=0;z<w;++z) for(int x=0;x<w;++x) if(x<2*32||x>=6*32||z<2*32||z>=6*32) check(before[z*w+x].position.y==c.mesh->vertices[z*w+x].position.y,"local support");
 // Compare one-sided finite-difference second derivatives across an interior knot.
 { std::vector<float> knots={0,0,0,0,1,2,3,4,5,5,5,5}, control={0,2,-1,3,4,-2,1,0};
   auto eval=[&](float u){int span=BSplineBasis::FindSpan(knots,8,3,u); std::vector<float> basis; BSplineBasis::ComputeBasis(knots,span,u,3,basis); float y=0; for(int i=0;i<4;++i)y+=basis[i]*control[span-3+i]; return y;};
   const float h=.01f, y=eval(2.f); float left=(y-2*eval(2.f-h)+eval(2.f-2*h))/(h*h); float right=(eval(2.f+2*h)-2*eval(2.f+h)+y)/(h*h); check(std::abs(left-right)<.25f,"C2 continuity"); }
 c.Resize(4,4); check(c.Heights[0]==2 && c.Heights[3*4+3]==4,"resize"); c.Resize(8,8); check(c.Heights[0]==2 && c.Heights[3*8+3]==4 && c.Heights[7*8+7]==0,"resize expand");
 FSaveArchive save; c.Serialize(save); ULandscapeComponent loaded; FLoadArchive input(save.str()); loaded.Serialize(input); check(loaded.Heights==c.Heights && loaded.Spacing==c.Spacing && loaded.mesh->AssetId()!=c.mesh->AssetId(),"serialization"); FLoadArchive missing(""); ULandscapeComponent defaults; defaults.Serialize(missing); check(defaults.NumX==8&&defaults.Spacing==1&&defaults.Heights==std::vector<float>(64,0),"missing fields");
 AActor actor; auto* land=new ULandscapeComponent; land->SetHeight(3,3,7); actor.SetMesh(land); EditorAccess editor; std::unique_ptr<AActor> clone(editor.CloneActor(&actor)); auto* cl=dynamic_cast<ULandscapeComponent*>(clone->mesh); check(cl && cl->Heights==land->Heights && cl->mesh->AssetId()!=land->mesh->AssetId(),"undo clone"); if(cl) { cl->SetHeight(3,3,9); check(land->Heights[27]==7,"clone independence"); }
 check(FEditorDeletionTestAccess::UndoRestores(),"undo redo");
 UWorld world; auto* a=new AActor; auto* l=new ULandscapeComponent; l->SetHeight(2,2,3); a->SetMesh(l); world.Spawn(a); std::unique_ptr<UWorld> pie(editor.CopyWorld(world,true)); auto* pl=dynamic_cast<ULandscapeComponent*>(pie->GetScene().Actors[0]->mesh); check(pl && pl->mesh->AssetId()!=l->mesh->AssetId() && pl->Heights==l->Heights,"PIE clone"); std::unique_ptr<UWorld> round(FWorldSerializer::Load(FWorldSerializer::Save(world))); auto* rl=dynamic_cast<ULandscapeComponent*>(round->GetScene().Actors[0]->mesh); check(rl && rl->Heights==l->Heights,"world factory roundtrip");
 auto start=std::chrono::steady_clock::now(); ULandscapeComponent large; large.Resize(64,64); auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count(); std::printf("64x64 vertices=%zu build_ms=%lld vertex_bytes=%zu index_bytes=%zu\n",large.mesh->vertices.size(),(long long)ms,large.mesh->vertices.size()*sizeof(Vertex),large.mesh->indices.size()*sizeof(uint32_t)); check(large.mesh->vertices.size()==489u*489u,"max grid");
 std::printf("LandscapeTest failures=%d\n",failures); return failures?1:0;
}
