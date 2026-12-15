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
#include <cstring>
#include <filesystem>
#include <memory>
#include <vector>
struct EditorAccess : EditorEngine { using EditorEngine::CloneActor; using EditorEngine::CopyWorld; };
struct FEditorDeletionTestAccess {
 static bool OpenKeepsOwnMesh() {
   EditorEngine editor; editor.editorWorld_=new UWorld;
   auto* oldActor=new AActor; oldActor->name="Terrain"; oldActor->SetMesh(new ULandscapeComponent); editor.editorWorld_->Spawn(oldActor);
   auto* incoming=new UWorld; auto* newActor=new AActor; newActor->name="Terrain"; auto* terrain=new ULandscapeComponent;
   newActor->SetMesh(terrain); incoming->Spawn(newActor); UMesh* loadedMesh=terrain->mesh;
   editor.SetEditorWorld(incoming, "Opened");
   return terrain->mesh==loadedMesh;
 }
 static bool BoundedSnapshots() {
   const auto existingWorlds=UWorld::LiveWorldCount();
   EditorEngine editor; editor.editorWorld_=new UWorld;
   auto* actor=new AActor; auto* landscape=new ULandscapeComponent; landscape->SamplesPerSpan=16; landscape->Resize(64,64); actor->SetMesh(landscape); editor.editorWorld_->Spawn(actor);
   auto* cube=new AActor; cube->SetMesh(new UMeshComponent); editor.editorWorld_->Spawn(cube);
   UMesh* shared=landscape->mesh;
   for(int i=0;i<64;++i) { editor.PushUndo(); cube->SetActorLocation(glm::vec3(float(i),0,0)); }
   if(editor.undoStack_.size()!=64 || landscape->mesh!=shared) return false;
   if(UWorld::LiveWorldCount()!=existingWorlds+1) return false;
   for(const auto& snapshot:editor.undoStack_) if(snapshot.empty()) return false;
   editor.Undo();
   auto* restored=dynamic_cast<ULandscapeComponent*>(editor.editorWorld_->GetScene().Actors[0]->mesh);
   if(!restored || restored->mesh!=shared) return false;
   editor.PushUndo(); auto first=editor.undoStack_.front(); ACamera camera; camera.eye={3,7,9}; camera.SetOrientation(0,-35); camera.SetFOV(60,800.f/600.f);
   editor.BeginLandscapeDrag(restored,65,300,camera,600); editor.UpdateLandscapeDrag(290); editor.EndLandscapeDrag(true);
   return editor.undoStack_.size()==64 && editor.undoStack_.front()==first;
 }
 static bool LandscapeHistory() {
   const auto existingWorlds=UWorld::LiveWorldCount();
   EditorEngine editor; editor.editorWorld_=new UWorld;
   auto* actor=new AActor; auto* landscape=new ULandscapeComponent; landscape->Resize(12,12); landscape->SelectedX=4; landscape->SelectedZ=6; actor->SetMesh(landscape); editor.editorWorld_->Spawn(actor);
   UMesh* liveMesh=landscape->mesh;
   for(int i=1;i<=64;++i) { editor.PushUndo(); landscape->SetHeight(1,1,float(i)); }
   if (editor.undoStack_.size()!=64 || landscape->mesh!=liveMesh) return false;
   if(UWorld::LiveWorldCount()!=existingWorlds+1) return false;
   for(const auto& snapshot:editor.undoStack_) if(snapshot.empty()) return false;
   for(int expected=63;expected>=0;--expected) {
       editor.Undo(); auto* current=dynamic_cast<ULandscapeComponent*>(editor.editorWorld_->GetScene().Actors[0]->mesh);
       if(!current || !current->mesh || current->Heights[13]!=float(expected) || current->SelectedX!=4 || current->SelectedZ!=6) return false;
       ULandscapeComponent reference(*current); reference.Rebuild();
       if(current->LastUpdatedVertexCount()>=current->mesh->vertices.size() || current->mesh->vertices.size()!=reference.mesh->vertices.size()) return false;
       for(size_t n=0;n<current->mesh->vertices.size();++n) if(current->mesh->vertices[n].position!=reference.mesh->vertices[n].position || current->mesh->vertices[n].normal!=reference.mesh->vertices[n].normal) return false;
       if(UWorld::LiveWorldCount()!=existingWorlds+1) return false;
   }
   for(int expected=1;expected<=64;++expected) { editor.Redo(); auto* current=dynamic_cast<ULandscapeComponent*>(editor.editorWorld_->GetScene().Actors[0]->mesh); if(!current || !current->mesh || current->Heights[13]!=float(expected) || current->LastUpdatedVertexCount()>=current->mesh->vertices.size()) return false; }
   return true;
 }
 static bool Interaction() {
   if(EditorEngine::LandscapePickPriority(true,3)!=1 || EditorEngine::LandscapePickPriority(true,-1)!=0 || EditorEngine::LandscapePickPriority(false,-1)!=2) return false;
   EditorEngine editor; editor.editorWorld_=new UWorld; auto* actor=new AActor; actor->name="Terrain"; auto* landscape=new ULandscapeComponent; actor->SetMesh(landscape); editor.editorWorld_->Spawn(actor); editor.selected_=0;
   ACamera camera; camera.eye={3.5f,7.f,9.f}; camera.SetOrientation(0,-35); camera.SetFOV(60,800.f/600.f);
   glm::vec2 point; if(!EditorEngine::ProjectLandscapePoint(*landscape,camera,27,{10,20},{800,600},point) || point.x<10 || point.x>810 || point.y<20 || point.y>620) return false;
   glm::vec2 corner; if(!EditorEngine::ProjectLandscapePoint(*landscape,camera,0,{10,20},{800,600},corner)) return false;
   if(EditorEngine::PickLandscapeControlPoint(*landscape,camera,{10,20},{800,600},corner+glm::vec2(9,0))!=0 ||
      EditorEngine::PickLandscapeControlPoint(*landscape,camera,{10,20},{800,600},corner+glm::vec2(9.1f,0))==0) return false;
   if(!editor.HandleLandscapeViewportInput(landscape,camera,{10,20},{800,600},corner,true,true,false,false,true)) return false;
   editor.HandleLandscapeViewportInput(landscape,camera,{10,20},{800,600},corner+glm::vec2(0,-10),false,true,false,false,true);
   if(landscape->Heights[0]<=0) return false;
   editor.HandleLandscapeViewportInput(landscape,camera,{10,20},{800,600},corner,false,false,true,false,true);
   if(landscape->Heights[0]!=0 || !editor.undoStack_.empty()) return false;
   landscape->SetHeight(3,3,-2); glm::vec2 hidden;
   if(!EditorEngine::ProjectLandscapePoint(*landscape,camera,27,{10,20},{800,600},hidden) ||
      EditorEngine::PickLandscapeControlPoint(*landscape,camera,{10,20},{800,600},hidden)==27) return false;
   landscape->SetHeight(3,3,0);
   auto pending=std::make_shared<FViewportPickRequest>(); editor.viewportPick_=pending;
   if(!editor.BeginLandscapeDrag(landscape,27,300,camera,600) || editor.viewportPick_) return false;
   editor.UpdateLandscapeDrag(290); const float moved=landscape->Heights[27];
   // Independently precomputed from the camera and 10-pixel motion.
   if(std::abs(moved-0.17769095f)>1.e-5f || editor.undoStack_.size()!=1) return false;
   editor.UpdateLandscapeDrag(280); if(editor.undoStack_.size()!=1 || landscape->Heights[27]<=moved) return false;
   editor.EndLandscapeDrag(true); if(landscape->Heights[27]!=0 || !editor.undoStack_.empty()) return false;
   landscape->HeightScale=-1; landscape->Rebuild(); editor.BeginLandscapeDrag(landscape,27,300,camera,600); editor.UpdateLandscapeDrag(290);
   if(landscape->Heights[27]>=0) return false; editor.EndLandscapeDrag(true); landscape->HeightScale=1; landscape->Rebuild();
   editor.BeginLandscapeDrag(landscape,27,300,camera,600); editor.UpdateLandscapeDrag(275); const float committed=landscape->Heights[27]; editor.EndLandscapeDrag(false);
   editor.Undo(); auto* u=dynamic_cast<ULandscapeComponent*>(editor.editorWorld_->GetScene().Actors[0]->mesh); if(!u || u->Heights[27]!=0 || editor.redoStack_.size()!=1) return false;
   editor.BeginLandscapeDrag(u,27,300,camera,600); editor.UpdateLandscapeDrag(290); editor.EndLandscapeDrag(true);
   if(u->Heights[27]!=0 || editor.redoStack_.size()!=1) return false;
   editor.Redo(); auto* r=dynamic_cast<ULandscapeComponent*>(editor.editorWorld_->GetScene().Actors[0]->mesh); if(!r || r->Heights[27]!=committed) return false;
   namespace fs=std::filesystem; auto dir=fs::temp_directory_path()/("landscape-bake-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
   editor.contentDir_=dir.string(); std::string path; if(!editor.BakeLandscape(*r,path)) return false;
   std::unique_ptr<UMesh> baked(UMesh::LoadBinary(path.c_str())); bool ok=baked && baked->vertices.size()==r->mesh->vertices.size() && baked->indices==r->mesh->indices;
   if(ok) for(size_t i=0;i<baked->vertices.size();++i) if(baked->vertices[i].position!=r->mesh->vertices[i].position || baked->vertices[i].normal!=r->mesh->vertices[i].normal || baked->vertices[i].uv!=r->mesh->vertices[i].uv) {ok=false;break;}
   std::error_code ec; fs::remove(path,ec); fs::remove(dir,ec); return ok;
 }
 static bool OtherActionDuringDrag() {
   EditorEngine editor; editor.editorWorld_=new UWorld; auto* actor=new AActor; actor->name="Landscape"; auto* landscape=new ULandscapeComponent;
   actor->SetMesh(landscape); editor.editorWorld_->Spawn(actor); editor.selected_=0; editor.CopySelected();
   ACamera camera; camera.eye={3.5f,7,9}; camera.SetOrientation(0,-35); camera.SetFOV(60,800.f/600.f);
   editor.BeginLandscapeDrag(landscape,27,300,camera,600); editor.UpdateLandscapeDrag(290); const float h=landscape->Heights[27];
   editor.PasteClipboard(); if(!editor.landscapeDrag_ || h<=0) return false; editor.EndLandscapeDrag(true);
   if(editor.editorWorld_->GetScene().Actors.size()!=2 || landscape->Heights[27]!=0 || editor.undoStack_.size()!=1 || editor.revision_==editor.savedRevision_) return false;
   editor.Undo(); auto* after=dynamic_cast<ULandscapeComponent*>(editor.editorWorld_->GetScene().Actors[0]->mesh);
   if(editor.editorWorld_->GetScene().Actors.size()!=1 || !after || after->Heights[27]!=0 || editor.revision_!=editor.savedRevision_) return false;
   editor.Redo(); after=dynamic_cast<ULandscapeComponent*>(editor.editorWorld_->GetScene().Actors[0]->mesh);
   return after && after->Heights[27]==0 && editor.editorWorld_->GetScene().Actors.size()==2 && editor.revision_!=editor.savedRevision_;
 }
 static bool OtherActionAtHistoryCap() {
   EditorEngine editor; editor.editorWorld_=new UWorld; auto* actor=new AActor; actor->name="Cap"; auto* landscape=new ULandscapeComponent;
   landscape->Resize(4,4); actor->SetMesh(landscape); editor.editorWorld_->Spawn(actor); editor.selected_=0; editor.CopySelected();
   for(int i=0;i<64;++i) { editor.PushUndo(); actor->SetActorLocation({float(i),0,0}); }
   auto second=editor.undoStack_[1]; ACamera camera; camera.eye={3.5f,7,9}; camera.SetOrientation(0,-35); camera.SetFOV(60,800.f/600.f);
   editor.BeginLandscapeDrag(landscape,5,300,camera,600); editor.UpdateLandscapeDrag(290); editor.PasteClipboard(); editor.EndLandscapeDrag(true);
   return editor.undoStack_.size()==64 && editor.undoStack_.front()==second && landscape->Heights[5]==0 && editor.editorWorld_->GetScene().Actors.size()==2;
 }
 static bool Clipboard() {
   EditorEngine editor; editor.editorWorld_=new UWorld; auto* actor=new AActor; auto* landscape=new ULandscapeComponent;
   actor->SetMesh(landscape); editor.editorWorld_->Spawn(actor); editor.selected_=0;
   landscape->SetHeight(1,1,3); editor.CopySelected();
   if(editor.clipboard_.empty()) return false;
   landscape->SetHeight(1,1,9); editor.PasteClipboard(); auto* copy=dynamic_cast<ULandscapeComponent*>(editor.editorWorld_->GetScene().Actors.back()->mesh);
   return copy && copy->mesh && copy->Heights[9]==3;
 }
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
 { ULandscapeComponent corners; corners.Resize(6,9); corners.HeightScale=2; corners.SetHeight(0,0,1); corners.SetHeight(5,0,2); corners.SetHeight(0,8,3); corners.SetHeight(5,8,4);
   int width=(6-3)*8+1; int last=(9-3)*8*width; const auto& v=corners.mesh->vertices;
   check(v[0].position.y==2 && v[width-1].position.y==4 && v[last].position.y==6 && v.back().position.y==8,"four scaled corners"); }
 { ULandscapeComponent live; ULandscapeComponent shared(live);
   live.mesh->SetInteractiveEditing(true); live.SetHeight(3,3,1.f);
   check(live.mesh->IsInteractiveEditing() && !shared.mesh->IsInteractiveEditing(),"interactive flag follows copy on write");
   live.mesh->SetInteractiveEditing(false); }
 { ULandscapeComponent terrain; FRenderScene scene; FRenderMeshInstance instance; instance.mesh=terrain.mesh; instance.objectIdentity=instance.componentIdentity=77; scene.meshes.push_back(instance);
   FRaySceneCache cache; cache.Prepare(scene); const auto builds=cache.Stats().blasBuilds+cache.Stats().blasRebuilds;
   terrain.mesh->SetInteractiveEditing(true);
   for(int i=1;i<=5;++i) { terrain.SetHeight(3,3,float(i)); cache.Prepare(scene); check(cache.Stats().blasBuilds+cache.Stats().blasRebuilds==builds,"no per-frame interactive BLAS rebuild"); }
   terrain.mesh->SetInteractiveEditing(false); cache.Prepare(scene); check(cache.Stats().blasBuilds+cache.Stats().blasRebuilds==builds+1,"one BLAS rebuild on release");
   FRaySceneCache firstSeen; terrain.mesh->SetInteractiveEditing(true); firstSeen.Prepare(scene);
   check(firstSeen.Stats().blasBuilds==0,"defer first BLAS seen mid-drag");
   terrain.mesh->SetInteractiveEditing(false); firstSeen.Prepare(scene); check(firstSeen.Stats().blasBuilds==1,"build first BLAS on release");
   auto& material=terrain.mesh->material; material.bTessellation=true; material.displacementMagnitude=.1f;
   material.displacementPixels.width=2; material.displacementPixels.height=2; material.displacementPixels.channels=1; material.displacementPixels.data={0,255,255,0}; material.MarkRuntimeDirty();
   scene.meshes[0].materialOverride=ResolveRenderMaterial(material); FRaySceneCache displaced; displaced.Prepare(scene,true);
   const auto bakedBuilds=displaced.Stats().blasBuilds+displaced.Stats().blasRebuilds;
   terrain.mesh->SetInteractiveEditing(true); for(int i=6;i<=8;++i) { terrain.SetHeight(3,3,float(i)); displaced.Prepare(scene,true); check(displaced.Stats().blasBuilds+displaced.Stats().blasRebuilds==bakedBuilds,"no interactive displaced BLAS rebuild"); }
   terrain.mesh->SetInteractiveEditing(false); displaced.Prepare(scene,true); check(displaced.Stats().blasBuilds+displaced.Stats().blasRebuilds==bakedBuilds+1,"one displaced BLAS rebuild on release"); }
 c.SetHeight(0,0,2); c.SetHeight(7,7,3);
 c.Spacing=2; c.HeightScale=3; c.SamplesPerSpan=16; c.Rebuild();
 {int w=5*16+1, x=35,z=37; const auto& vs=c.mesh->vertices; const auto& n=vs[z*w+x].normal; float dx=(vs[z*w+x+1].position.y-vs[z*w+x-1].position.y)/(vs[z*w+x+1].position.x-vs[z*w+x-1].position.x); float dz=(vs[(z+1)*w+x].position.y-vs[(z-1)*w+x].position.y)/(vs[(z+1)*w+x].position.z-vs[(z-1)*w+x].position.z); check(glm::length(n-glm::normalize(glm::vec3(-dx,1,-dz)))<.003f,"normal finite difference"); }
 c.Resize(12,12); c.SetHeight(5,5,5); auto before=c.mesh->vertices; c.SetHeight(5,5,7); int w=9*16+1; for(int z=0;z<w;++z) for(int x=0;x<w;++x) if(x<2*16||x>=6*16||z<2*16||z>=6*16) check(before[z*w+x].position.y==c.mesh->vertices[z*w+x].position.y,"local support");
 // Evaluate the component's sampled surface on both sides of its u=2 knot.
 { ULandscapeComponent surface; surface.SamplesPerSpan=16;
   for(int x=0;x<8;++x) surface.Heights[3*8+x]=float((x*x+3*x)%7);
   surface.Rebuild(); const int w=5*16+1, z=2*16, k=2*16; const auto& v=surface.mesh->vertices;
   auto y=[&](int x){ return v[z*w+x].position.y; }; const float left=(y(k)-2*y(k-1)+y(k-2))*256, right=(y(k+2)-2*y(k+1)+y(k))*256;
   check(std::abs(left-right)<.3f,"component C2 continuity"); }
 c.Resize(4,4); check(c.Heights[0]==2 && c.Heights[3*4+3]==4,"resize"); c.Resize(8,8); check(c.Heights[0]==2 && c.Heights[3*8+3]==4 && c.Heights[7*8+7]==0,"resize expand");
 { std::unique_ptr<UActorComponent> factory(FComponentFactory::Create("LandscapeComponent")); auto* deferred=dynamic_cast<ULandscapeComponent*>(factory.get());
   check(deferred && deferred->mesh==nullptr,"loading factory defers first build");
   if(deferred) { FLoadArchive fields("NumX = 4\nNumZ = 4\n"); deferred->Serialize(fields); check(deferred->mesh && deferred->mesh->GeometryRevision()==2,"loading builds once"); } }
 FSaveArchive save; c.Serialize(save); ULandscapeComponent loaded; FLoadArchive input(save.str()); loaded.Serialize(input); check(loaded.Heights==c.Heights && loaded.Spacing==c.Spacing && loaded.NumX==c.NumX && loaded.NumZ==c.NumZ && loaded.SamplesPerSpan==c.SamplesPerSpan && loaded.HeightScale==c.HeightScale && loaded.mesh->AssetId()!=c.mesh->AssetId(),"serialization"); FLoadArchive missing(""); ULandscapeComponent defaults; defaults.Serialize(missing); check(defaults.NumX==8&&defaults.Spacing==1&&defaults.Heights==std::vector<float>(64,0),"missing fields");
 { ULandscapeComponent partial; partial.SelectedX=7; partial.SelectedZ=-4; FLoadArchive in("NumX = 4\nNumZ = 6\nHeights = 5 6\n"); partial.Serialize(in);
   check(partial.NumX==4 && partial.NumZ==6 && partial.SamplesPerSpan==8 && partial.Heights.size()==24 && partial.Heights[0]==5 && partial.Heights[1]==6 && partial.Heights[2]==0 && partial.SelectedX==3 && partial.SelectedZ==0,"partial file and selection clamp");
   ULandscapeComponent drag; drag.Resize(16,8); drag.SetHeight(15,4,9); const auto original=drag.Heights;
   drag.ResizeFromReference(5,8,16,8,original); drag.ResizeFromReference(16,8,16,8,original);
   check(drag.Heights[4*16+15]==9,"grid drag retains initial heights"); }
 AActor actor; auto* land=new ULandscapeComponent; land->SetHeight(3,3,7); actor.SetMesh(land); EditorAccess editor; std::unique_ptr<AActor> clone(editor.CloneActor(&actor)); auto* cl=dynamic_cast<ULandscapeComponent*>(clone->mesh); check(cl && cl->Heights==land->Heights && cl->mesh==land->mesh,"undo clone shares mesh"); if(cl) { cl->SetHeight(3,3,9); check(land->Heights[27]==7 && cl->mesh!=land->mesh && cl->mesh->AssetId()!=land->mesh->AssetId(),"clone independence"); }
 check(FEditorDeletionTestAccess::UndoRestores(),"undo redo");
 check(FEditorDeletionTestAccess::OpenKeepsOwnMesh(),"file open retains loaded landscape mesh");
 check(FEditorDeletionTestAccess::OtherActionAtHistoryCap(),"paste and cancel preserve correct capped history");
 check(FEditorDeletionTestAccess::OtherActionDuringDrag(),"paste survives drag cancellation with correct undo revisions");
 check(FEditorDeletionTestAccess::Interaction(),"point picking, drag, cancel, undo, redo and bake");
 check(FEditorDeletionTestAccess::Clipboard(),"clipboard stores no mesh and pastes original heights");
 check(FEditorDeletionTestAccess::LandscapeHistory(),"64 landscape edits and complete undo redo");
 UWorld world; auto* a=new AActor; auto* l=new ULandscapeComponent; l->SetHeight(2,2,3); a->SetMesh(l); world.Spawn(a); std::unique_ptr<UWorld> pie(editor.CopyWorld(world,true)); auto* pl=dynamic_cast<ULandscapeComponent*>(pie->GetScene().Actors[0]->mesh); check(pl && pl->mesh==l->mesh && pl->Heights==l->Heights,"PIE clone"); std::unique_ptr<UWorld> round(FWorldSerializer::Load(FWorldSerializer::Save(world))); auto* rl=dynamic_cast<ULandscapeComponent*>(round->GetScene().Actors[0]->mesh); check(rl && rl->Heights==l->Heights,"world factory roundtrip");
 check(FEditorDeletionTestAccess::BoundedSnapshots(),"64 undo snapshots share mesh during cube moves");
 auto start=std::chrono::steady_clock::now(); ULandscapeComponent large; large.SamplesPerSpan=99; large.Resize(64,64); auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count(); std::printf("64x64 vertices=%zu build_ms=%lld vertex_bytes=%zu index_bytes=%zu\n",large.mesh->vertices.size(),(long long)ms,large.mesh->vertices.size()*sizeof(Vertex),large.mesh->indices.size()*sizeof(uint32_t)); check(large.mesh->vertices.size()==977u*977u && large.SamplesPerSpan==16,"max grid");
 { ULandscapeComponent shared(large); auto oldId=large.mesh->AssetId();
   auto startPartial=std::chrono::steady_clock::now(); large.SetHeight(32,32,4.f); auto partialMs=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-startPartial).count();
   check(large.mesh->AssetId()!=oldId && shared.mesh->AssetId()==oldId && shared.Heights[32*64+32]==0.f,"partial copy on write");
   check(large.LastUpdatedVertexCount()<=65u*65u,"partial support count");
   ULandscapeComponent reference(large); reference.Rebuild();
   check(large.mesh->vertices.size()==reference.mesh->vertices.size(),"partial vertex count");
   for(size_t i=0;i<large.mesh->vertices.size();++i) { const auto& a=large.mesh->vertices[i]; const auto& b=reference.mesh->vertices[i];
     if(std::memcmp(&a.position,&b.position,sizeof(a.position)) || std::memcmp(&a.normal,&b.normal,sizeof(a.normal)) || std::memcmp(&a.uv,&b.uv,sizeof(a.uv)) || std::memcmp(&a.displacementNormal,&b.displacementNormal,sizeof(a.displacementNormal)) || std::memcmp(&a.displacementUV,&b.displacementUV,sizeof(a.displacementUV)) || std::memcmp(&a.tangent,&b.tangent,sizeof(a.tangent))) { check(false,"partial matches full vertices"); break; } }
   auto startNext=std::chrono::steady_clock::now(); large.SetHeight(32,32,5.f);
   auto nextMs=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-startNext).count();
   std::printf("partial drag vertices=%zu cow_ms=%lld next_ms=%lld\n",large.LastUpdatedVertexCount(),(long long)partialMs,(long long)nextMs); }
 std::printf("LandscapeTest failures=%d\n",failures); return failures?1:0;
}

