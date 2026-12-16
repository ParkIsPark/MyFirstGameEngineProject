#include "EditorEngine.h"
#include "FArchive.h"
#include "../Engine/Core/Reflection/ReflectMacros.h"
#include "FWorldSerializer.h"
#include "AActor.h"
#include "UScene.h"
#include "UMeshComponent.h"
#include "UMaterial.h"
#include "UObjImporter.h"
#include "UBoxComponent.h"
#include "UScriptComponent.h"
#include "UScriptWorldSubsystem.h"
#include "FIniFile.h"
#include "ULandscapeComponent.h"
#include "UI/FEditorPanels.h"
#include "UI/FEditorWidgets.h"
#include "../Engine/UI/FWidgetApplication.h"
#include "../Engine/UI/UWidget.h"
#include "../Engine/UI/UButton.h"
#include "../Engine/UI/UCanvasPanel.h"
#include "../Engine/UI/UEditableText.h"
#include "../Engine/Render/FScene.h"
#include "../Engine/Render/FPrimitiveSceneProxy.h"
#include "../Engine/Render/RenderCommand.h"
#include "imgui.h"
#include "imgui_internal.h"
#define GLFW_INCLUDE_NONE
#define GLFW_DLL
#include <GLFW/glfw3.h>
#include <cassert>
#include <crtdbg.h>
#include <fstream>
#include <iostream>
#include <memory>
#include <limits>
#include <chrono>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef NDEBUG
#error EditorWorldCopyTest requires assertions enabled
#endif

class ATestSpinner : public AActor {
public:
    float Speed = 3.5f;
    std::string Label;
    static FClassInfo* StaticClassInfo();
    const char* TypeName() const override { return "TestSpinner"; }
};
REFLECT_BEGIN(ATestSpinner, AActor, "TestSpinner") PROP(Speed, PF_Editable|PF_Saved) PROP(Label, PF_Editable|PF_Saved) REFLECT_END()
class AConstructedMesh : public AActor {
public:
    UMeshComponent* builtin = nullptr;
    AConstructedMesh() { builtin = new UMeshComponent(); SetMesh(builtin); }
    const char* TypeName() const override { return "ConstructedMesh"; }
};
class ANamedDefaultMesh : public AActor {
public:
    UMeshComponent* builtin;
    ANamedDefaultMesh() { builtin=CreateDefaultSubobject<UMeshComponent>("Visual"); builtin->meshRef="Cube 1 1 1"; builtin->mesh=UMesh::Resolve(builtin->meshRef); SetMesh(builtin); }
    const char* TypeName() const override { return "NamedDefaultMesh"; }
};
class AWideAttachment : public AActor {
public:
    AWideAttachment() {
        auto* pivot=CreateDefaultSubobject<USceneComponent>("Pivot"); pivot->AttachTo(RootComponent);
        for(int i=0;i<600;++i) { auto* child=CreateDefaultSubobject<USceneComponent>("Child"+std::to_string(i)); child->AttachTo(RootComponent); }
    }
    const char* TypeName() const override { return "WideAttachment"; }
};
class AMixedSubobjects : public AActor {
public:
    UMeshComponent* builtin;
    USceneComponent* named;
    AMixedSubobjects() {
        builtin = new UMeshComponent(); SetMesh(builtin);
        named = CreateDefaultSubobject<USceneComponent>("NamedChild");
        named->AttachTo(RootComponent);
    }
    const char* TypeName() const override { return "MixedSubobjects"; }
};
class ANativeLayoutA : public AActor {
public:
    UMeshComponent *head, *removed, *body;
    ANativeLayoutA() {
        head = CreateDefaultSubobject<UMeshComponent>("Head");
        removed = CreateDefaultSubobject<UMeshComponent>("Removed");
        body = CreateDefaultSubobject<UMeshComponent>("Body"); SetMesh(body);
    }
    const char* TypeName() const override { return "NativeLayout"; }
};
class ANativeLayoutB : public AActor {
public:
    UMeshComponent *body, *added, *head;
    ANativeLayoutB() {
        body = CreateDefaultSubobject<UMeshComponent>("Body"); SetMesh(body);
        added = CreateDefaultSubobject<UMeshComponent>("Added");
        head = CreateDefaultSubobject<UMeshComponent>("Head");
        added->MaxDrawDistance = 44.f;
    }
    const char* TypeName() const override { return "NativeLayout"; }
};
class ANativeLayoutChanged : public AActor {
public:
    UBoxComponent* body;
    ANativeLayoutChanged() { body = CreateDefaultSubobject<UBoxComponent>("Body"); SetPhysics(body); }
    const char* TypeName() const override { return "NativeLayout"; }
};
class AThrowingActor : public AActor {
public:
    static int live;
    AThrowingActor() { ++live; }
    ~AThrowingActor() override { --live; }
    const char* TypeName() const override { return "ThrowingActor"; }
    void Serialize(FArchive&) override { throw std::runtime_error("test serialization failure"); }
};
int AThrowingActor::live = 0;
class FThrowingComponent : public UActorComponent {
public:
    static int live;
    FThrowingComponent() { ++live; }
    ~FThrowingComponent() override { --live; }
    std::string_view TypeName() const override { return "ThrowingComponent"; }
    void Serialize(FArchive&) override { throw std::runtime_error("test component failure"); }
};
int FThrowingComponent::live = 0;
class FLoadThrowComponent : public UActorComponent {
public:
    std::string_view TypeName() const override { return "LoadThrowComponent"; }
    void Serialize(FArchive& ar) override { if(ar.IsLoading()) throw std::runtime_error("load-only failure"); UActorComponent::Serialize(ar); }
};
class FProxyThrowComponent : public UPrimitiveComponent {
public:
    static bool fail;
    std::string_view TypeName() const override { return "ProxyThrowComponent"; }
    FPrimitiveSceneProxy* CreateSceneProxy() override { if (fail) throw std::runtime_error("proxy failure"); return nullptr; }
};
bool FProxyThrowComponent::fail=false;
struct FProxyGoodComponent : UPrimitiveComponent { FPrimitiveSceneProxy* CreateSceneProxy() override { return new FPrimitiveSceneProxy(); } };
struct AProxyThrowActor : AActor {
    static int live;
    AProxyThrowActor() { ++live; AddComponent<FProxyGoodComponent>(); AddComponent<FProxyThrowComponent>(); }
    ~AProxyThrowActor() override { --live; }
    const char* TypeName() const override { return "ProxyThrowActor"; }
};
int AProxyThrowActor::live=0;
struct FInputStateTestAccess {
    static void SetEdges(FInputState& state, std::vector<FInputEdge> edges) { state.edges_=std::move(edges); state.ApplyEdges(); }
    static void SetKey(FInputState& state,int key,bool held) { state.keys_[key]=held; }
    static void SetMouse(FInputState& state,int button,bool held) { state.buttons_[button]=held; }
};
class FUnknownComponent : public UActorComponent {
public:
    std::string_view TypeName() const override { return "UnknownBeforeLandscapes"; }
};
struct FEditorDeletionTestAccess {
    static void Run() {
        {
            namespace fs = std::filesystem;
            const auto root = fs::temp_directory_path() / ("editor-material-temp-collision-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            assert(fs::create_directory(root));
            const auto target = root / "Asset.material";
            // Reserve the first generated name before any material save in this process.
            const auto collision = root / (L".material-" + std::to_wstring(GetCurrentProcessId()) + L"-0.saving");
            const std::string original = "another writer's generated temp";
            std::ofstream(collision, std::ios::binary) << original;
            Material asset;
            asset.roughness = .25f;
            assert(UMaterial::Save(target.string(), asset));
            assert(fs::is_regular_file(target) && UMaterial::Resolve(target.string())->roughness == .25f);
            {
                std::ifstream file(collision, std::ios::binary);
                assert(std::string(std::istreambuf_iterator<char>(file), {}) == original);
            }
            UMaterial::RemapCachedPaths(root, {});
            assert(fs::remove(target) && fs::remove(collision) && fs::remove(root));
        }
        { float value[3]={2.f,4.f,-6.f}; EditorWidgets::ApplyProportionalScale(value,1,4.f,10.f);
          assert(value[0]==5.f && value[1]==10.f && value[2]==-15.f);
          float zero[3]={2.f,0.f,-3.f}; EditorWidgets::ApplyProportionalScale(zero,1,0.f,7.f);
          assert(zero[0]==7.f && zero[1]==7.f && zero[2]==7.f);
          float pair[2]={2.f,4.f}; EditorWidgets::ApplyProportionalValues(pair,2,0,2.f,6.f); assert(pair[0]==6.f && pair[1]==12.f);
          float four[4]={1.f,2.f,3.f,4.f}; EditorWidgets::ApplyProportionalValues(four,4,3,4.f,8.f); assert(four[0]==2.f && four[1]==4.f && four[2]==6.f && four[3]==8.f); }
        {
            auto mesh=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.5f)));
            { float t,u,v; int tri; URay ray(glm::vec3(0,0,1),glm::vec3(0,0,-1));
              assert(mesh->intersectInRange(ray,glm::mat4(1.f),.75f,2.f,t,tri,u,v) && t>1.4f && t<1.6f);
              assert(!mesh->intersectInRange(ray,glm::mat4(1.f),.75f,1.25f,t,tri,u,v)); }
            EditorEngine editor; editor.editorWorld_=new UWorld();
            auto* actor=new AActor(); auto* hidden=&actor->AddComponent<UMeshComponent>(); hidden->mesh=mesh.get(); hidden->SetRelativeLocation({0,0,-2}); hidden->SetVisible(false);
            auto* visible=&actor->AddComponent<UMeshComponent>(); visible->mesh=mesh.get(); visible->SetRelativeLocation({0,0,-4}); editor.editorWorld_->Spawn(actor);
            auto* nearActor=new AActor(); auto* nearMesh=&nearActor->AddComponent<UMeshComponent>(); nearMesh->mesh=mesh.get(); nearMesh->SetRelativeLocation({0,0,-.05f}); nearMesh->SetRelativeScale(glm::vec3(.01f)); editor.editorWorld_->Spawn(nearActor);
            ACamera camera; camera.SetFOV(60.f,1.f); UMeshComponent* hit=nullptr;
            auto* farActor=new AActor(); auto* farMesh=&farActor->AddComponent<UMeshComponent>(); farMesh->mesh=mesh.get(); farMesh->SetRelativeLocation({0,0,-2000}); editor.editorWorld_->Spawn(farActor);
            visible->SetVisible(false); assert(!editor.PickActorAt(camera,50,50,101,101,false,&hit) && !hit); visible->SetVisible(true);
            assert(editor.PickActorAt(camera,50,50,101,101,false,&hit) && hit==visible);
            assert(!editor.PickActorAt(camera,-1,50,101,101,true,&hit) && editor.selected_==0);
            assert(!editor.PickActorAt(camera,-1,50,101,101,false,&hit) && editor.selected_==-1);
            assert(editor.PickActorAt(camera,50,50,101,101,false,&hit) && hit==visible);
            editor.ApplyMaterialToComponent(*hit,"Content/chosen.material");
            assert(visible->materialRef=="Content/chosen.material" && hidden->materialRef.empty());
            actor->SetActorRotation({0,90,0}); editor.viewportProjection_=1; editor.FocusActor(0);
            assert(glm::length(editor.orthoCenter_-visible->GetWorldLocation())<.001f);
        }
        {
            auto blockerMesh = std::make_unique<UMesh>();
            blockerMesh->vertices = {
                {{-1,-1,0}, {0,0,1}, {0,0}}, {{1,-1,0}, {0,0,1}, {1,0}}, {{0,1,0}, {0,0,1}, {.5f,1}}
            };
            blockerMesh->indices = {0, 1, 2, 0, 1, 2};
            blockerMesh->materials.resize(2);
            blockerMesh->materials[1].blendMode = EMaterialBlendMode::Translucent;
            blockerMesh->materials[1].opacity = .5f;
            blockerMesh->triMaterial = {0, 1};
            blockerMesh->FinalizeGeometry();
            auto paneMesh = std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.5f)));
            paneMesh->material.blendMode = EMaterialBlendMode::Translucent;
            paneMesh->material.opacity = .5f;
            EditorEngine editor;
            editor.editorWorld_ = new UWorld();
            auto* blocker = new AActor();
            auto& blockerComponent = blocker->AddComponent<UMeshComponent>();
            blockerComponent.mesh = blockerMesh.get();
            blockerComponent.SetRelativeLocation({0,0,-4});
            editor.editorWorld_->Spawn(blocker);
            auto* pane = new AActor();
            auto& paneComponent = pane->AddComponent<UMeshComponent>();
            paneComponent.mesh = paneMesh.get();
            paneComponent.SetRelativeLocation({0,0,-2});
            editor.editorWorld_->Spawn(pane);
            editor.pickCamera_.SetFOV(60.f, 1.f);
            editor.pickX_ = editor.pickY_ = 50;
            editor.pickWidth_ = editor.pickHeight_ = 101;
            for (bool accelerated : {false, true}) {
                if (accelerated) blockerMesh->BuildBVH();
                float t, u, v;
                int tri = -1;
                assert(blockerComponent.intersect(URay({0,0,0}, {0,0,-1}), t, tri, u, v) && tri == 1);
                auto pick = std::make_shared<FViewportPickRequest>();
                pick->worldId = editor.editorWorld_->RenderHistoryId;
                pick->owner = reinterpret_cast<std::uintptr_t>(blocker);
                pick->component = reinterpret_cast<std::uintptr_t>(&blockerComponent);
                pick->ok = true;
                pick->ready.store(true, std::memory_order_release);
                const auto pickActor = [&] {
                    editor.viewportPick_ = pick;
                    editor.ApplyViewportPick();
                    return editor.selected_;
                };
                assert(pickActor() == 1);
                paneComponent.hasMaterialOverride = true;
                assert(pickActor() == 0);
                paneComponent.hasMaterialOverride = false;
                assert(pickActor() == 1);
            }
        }
        {
            int owner=0;
            FComponentFactory::Register("LoadThrowComponent",[]()->UActorComponent* { return new FLoadThrowComponent; },&owner);
            FActorFactory::Register("FactoryFails",[]()->AActor* { throw std::runtime_error("factory failed"); },&owner);
            EditorEngine editor; editor.editorWorld_=new UWorld();
            UWorld source; auto* actor=new AActor(); actor->AddComponent<FLoadThrowComponent>(); source.Spawn(actor);
            editor.clipboard_=FWorldSerializer::Save(source);
            editor.undoStack_.push_back("undo"); editor.undoRevisions_.push_back(1); editor.redoStack_.push_back("redo"); editor.redoRevisions_.push_back(2); editor.revision_=3;
            editor.PasteClipboard();
            assert(editor.editorWorld_->GetScene().Actors.empty() && editor.undoStack_.size()==1 && editor.redoStack_.size()==1 && editor.revision_==3 && editor.cbStatus_.find("load-only failure")!=std::string::npos);
            editor.clipboard_="WorldFormat = 3\n[Actor]\nType = FactoryFails\n"; editor.PasteClipboard();
            assert(editor.editorWorld_->GetScene().Actors.empty() && editor.undoStack_.size()==1 && editor.redoStack_.size()==1 && editor.cbStatus_.find("factory failed")!=std::string::npos);
            const auto path=std::filesystem::temp_directory_path() / ("editor-load-failure-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".world");
            std::ofstream(path) << FWorldSerializer::Save(source);
            editor.LoadWorld(path);
            assert(editor.editorWorld_->GetScene().Actors.empty() && editor.undoStack_.size()==1 && editor.redoStack_.size()==1 && editor.cbStatus_.find("load-only failure")!=std::string::npos);
            std::filesystem::remove(path);
            FComponentFactory::UnregisterModule(&owner); FActorFactory::UnregisterModule(&owner);
        }
        {
            namespace fs=std::filesystem;
            const auto previous=fs::current_path();
            const auto root=fs::temp_directory_path() / ("editor-history-move-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(root/"Content"); fs::current_path(root);
            EditorEngine editor; editor.editorWorld_=new UWorld(); editor.contentDir_="Content";
            std::ofstream("Content/Undo.mesh") << "mesh";
            editor.undoStack_.push_back("[Component]\nMesh = Content/Undo.mesh\n"); editor.undoRevisions_.push_back(1);
            assert(editor.ApplyContentMove("Undo.mesh","UndoMoved.mesh") && editor.undoStack_.empty());
            std::ofstream("Content/Redo.material") << "material";
            editor.redoStack_.push_back("[Component]\nMaterial = Content/Redo.material\n"); editor.redoRevisions_.push_back(1);
            assert(editor.ApplyContentMove("Redo.material","RedoMoved.material") && editor.redoStack_.empty());

            const fs::path korean = L"\ud55c\uae00.material";
            std::string legacy;
            if (EditorLegacyPathFromUtf8((fs::path("Content") / korean).generic_u8string(), legacy)) {
                assert(fs::path(legacy) == fs::path("Content") / korean);
                Material asset;
                assert(UMaterial::Save(legacy, asset));
                auto* actor = new AActor();
                auto* mesh = new UMeshComponent();
                actor->SetMesh(mesh);
                mesh->materialRef = legacy;
                editor.editorWorld_->Spawn(actor);
                assert(FWorldSerializer::SaveToFile(*editor.editorWorld_, fs::path("Content/Another.world")));
                editor.PushUndo();
                mesh->materialRef.clear();
                std::ofstream("Content/Unrelated.world", std::ios::binary)
                    << "WorldFormat = 3\n[Actor]\nType = Actor\nName = " << legacy << '\n';
                const auto references = editor.FindContentReferences(korean);
                assert(std::find(references.begin(), references.end(), "World: Another.world") != references.end());
                assert(std::find(references.begin(), references.end(), "World: Unrelated.world") == references.end());
                assert(std::find(references.begin(), references.end(), "Open world (including unsaved changes)") == references.end());
                assert(!editor.undoStack_.empty() && editor.ApplyContentMove(korean, "UnicodeMoved.material"));
                assert(editor.undoStack_.empty() && editor.undoRevisions_.empty());
                assert(fs::remove("Content/Another.world") && fs::remove("Content/Unrelated.world") && fs::remove("Content/UnicodeMoved.material"));
            } else {
                assert(GetACP() != 949);
            }
            fs::current_path(previous); fs::remove(root/"Content/UndoMoved.mesh"); fs::remove(root/"Content/RedoMoved.material"); fs::remove(root/"Content"); fs::remove(root);
        }
        {
            namespace fs=std::filesystem;
            const auto path=fs::temp_directory_path() / ("editor-malformed-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".world");
            std::ofstream(path) << "WorldFormat = 3\n[Actor\nType = Actor\n";
            EditorEngine editor; editor.editorWorld_=new UWorld();
            auto* original=editor.editorWorld_; editor.undoStack_.push_back("undo"); editor.undoRevisions_.push_back(1);
            editor.redoStack_.push_back("redo"); editor.redoRevisions_.push_back(2); editor.revision_=4; editor.savedRevision_=1;
            editor.RequestWorldAction(EditorEngine::EWorldRequest::Open,path);
            editor.ExecuteWorldAction();
            assert(editor.editorWorld_==original && editor.undoStack_.size()==1 && editor.redoStack_.size()==1 && editor.revision_==4 && !editor.cbStatus_.empty());
            std::ofstream(path) << "WorldFormat = 3\n[Actor]\nType = FutureActor\n[Component]\nType = FutureComponent\n";
            std::ofstream(path, std::ios::binary) << "\xEF\xBB\xBF" "WorldFormat = 3\n[Actor]\nType = FutureActor\n[Component]\nType = FutureComponent\n";
            std::unique_ptr<UWorld> unknown(FWorldSerializer::LoadEditorFile(path));
            assert(unknown && unknown->GetScene().Actors.size()==1 && unknown->GetScene().Actors[0]->unknownTypeName=="FutureActor");
            fs::remove(path);
            std::unique_ptr<UWorld> legacy(FWorldSerializer::LoadEditorFile("Test/Fixtures/WorldFormat1Mode2.world")); assert(legacy);
        }
        {
            namespace fs=std::filesystem;
            const auto root=fs::temp_directory_path() / ("world-bom-entrypoints-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(root/"Content");
            const auto path=root/"Content"/"bom.world";
            UWorld source; source.Spawn(new AActor()); source.GetScene().renderOverrides.rayTracing=true;
            const std::string serialized=FWorldSerializer::Save(source);
            { std::ofstream file(path,std::ios::binary); file << "\xEF\xBB\xBF" << serialized; assert(file.good()); }
            std::unique_ptr<UWorld> expected(FWorldSerializer::Load(serialized));
            std::unique_ptr<UWorld> fromPath(FWorldSerializer::LoadFromFile(path));
            std::unique_ptr<UWorld> fromString(FWorldSerializer::LoadFromFile(path.string().c_str()));
            std::unique_ptr<UWorld> contained(FWorldSerializer::LoadContainedFile(path,root));
            assert(expected && fromPath && fromString && contained);
            assert(expected->GetScene().Actors.size()==1);
            assert(fromPath->GetScene().renderOverrides.rayTracing==true && fromString->GetScene().renderOverrides.rayTracing==true && contained->GetScene().renderOverrides.rayTracing==true);
            assert(FWorldSerializer::Save(*fromPath)==FWorldSerializer::Save(*expected));
            assert(FWorldSerializer::Save(*fromString)==FWorldSerializer::Save(*expected));
            assert(FWorldSerializer::Save(*contained)==FWorldSerializer::Save(*expected));
            fs::remove(path); fs::remove(root/"Content"); fs::remove(root);
        }
        {
            namespace fs=std::filesystem;
            const auto previous=fs::current_path();
            const auto root=fs::temp_directory_path() / ("editor-native-drop-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(root/"Project/Content"); fs::create_directories(root/"External"); fs::current_path(root/"Project");
            std::ofstream("Content/model.obj") << "original";
            std::ofstream(root/"External/model.obj") << "mtllib model.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl sample\nf 1 2 3\n";
            std::ofstream(root/"External/model.mtl") << "newmtl sample\nKd 0.2 0.3 0.4\n";
            EditorEngine editor; editor.editorWorld_=new UWorld(); editor.contentDir_="Content";
            const auto drop=[&](const fs::path& path) { const auto utf8=path.u8string(); const char* text=utf8.c_str(); editor.HandleFileDrop(1,&text); };
            FMeshAssetRef sourcePin; sourcePin=UMesh::Resolve((root/"External/model.obj").string());
            drop(root/"External/model.obj");
            assert(sourcePin && UMesh::Resolve((root/"External/model.obj").string())!=static_cast<UMesh*>(sourcePin));
            std::ifstream original("Content/model.obj"); std::string originalText; std::getline(original,originalText); original.close();
            assert(originalText=="original" && fs::exists("Content/model_1.obj") && editor.editorWorld_->GetScene().Actors.size()==1);
            UMesh* imported=editor.editorWorld_->GetScene().Actors.back()->mesh->mesh;
            assert(imported && !imported->materials.empty() && imported->materials[0].baseColor.r < .5f);
            drop(root/"PROJECT/CONTENT/model_1.obj");
            assert(editor.editorWorld_->GetScene().Actors.size()==2 && !fs::exists("Content/model_1_1.obj") && fs::path(editor.editorWorld_->GetScene().Actors.back()->mesh->meshRef)==fs::path("Content/model_1.obj"));
            const auto legacyCopy=editor.CopyToContent((root/"External/model.obj").string());
            assert(!legacyCopy.empty() && fs::exists("Content/model_2.obj"));
            std::ofstream("Content/shared.mtl") << "existing";
            std::ofstream(root/"External/shared.mtl") << "different";
            std::ofstream(root/"External/conflict.obj") << "mtllib shared.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
            drop(root/"External/conflict.obj");
            assert(!fs::exists("Content/conflict.obj") && editor.editorWorld_->GetScene().Actors.size()==2 && !editor.cbStatus_.empty());
            std::ifstream sidecar("Content/shared.mtl"); std::string sidecarText; std::getline(sidecar,sidecarText); sidecar.close(); assert(sidecarText=="existing");
            const auto unicodeFolder=root/fs::path(L"\uc678\ubd80"); fs::create_directories(unicodeFolder);
            std::ofstream(unicodeFolder/"unicode.obj") << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
            drop(unicodeFolder/"unicode.obj");
            assert(fs::exists("Content/unicode.obj") && editor.editorWorld_->GetScene().Actors.size()==3);
            std::ofstream(root/"External/invalid.obj") << "not a mesh\n";
            drop(root/"External/invalid.obj");
            assert(editor.editorWorld_->GetScene().Actors.size()==3 && !fs::exists("Content/invalid.obj") && editor.cbStatus_.find("Could not import mesh")!=std::string::npos);
            std::ofstream(root/"External/invalid.obj") << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
            drop(root/"External/invalid.obj");
            assert(editor.editorWorld_->GetScene().Actors.size()==4 && fs::exists("Content/invalid.obj"));
            std::ofstream(root/"outside.mtl") << "newmtl sample\nKd 0.1 0.2 0.3\n";
            std::ofstream(root/"External/strict.obj") << "mtllib ../outside.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl sample\nf 1 2 3\n";
            const auto strictSource=root/"External/strict.obj";
            auto filter=[&](const fs::path& base,const std::string& text) { fs::path ignored; return IsEditorImportReferenceAllowed(strictSource,base.lexically_relative(strictSource.parent_path()),text,ignored); };
            auto strictParts=UObjImporter::LoadMulti(strictSource.string().c_str(),filter);
            assert(!strictParts.empty() && strictParts[0]->material.baseColor.r==Material().baseColor.r);
            for (auto* part:strictParts) delete part;
            std::ofstream(root/"outside.png") << "texture";
            std::ofstream(root/"External/strict.mtl") << "newmtl sample\nKd 0.2 0.3 0.4\nmap_Kd ../outside.png\n";
            std::ofstream(strictSource) << "mtllib strict.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl sample\nf 1 2 3\n";
            strictParts=UObjImporter::LoadMulti(strictSource.string().c_str(),filter);
            assert(!strictParts.empty() && strictParts[0]->material.baseColor.r<.5f && strictParts[0]->material.diffuseTexPath.empty());
            for (auto* part:strictParts) delete part;

            const std::string triangle = "v 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl sample\nf 1 2 3\n";
            std::ofstream(root/"External/drop-sidecars.obj") << "mtllib " << (root/"outside.mtl").generic_u8string()
                << "\nmtllib missing.mtl\n" << triangle;
            std::ofstream("Content/missing.mtl") << "newmtl sample\nKd .3 0 0\n";
            drop(root/"External/drop-sidecars.obj");
            auto* dropped = editor.editorWorld_->GetScene().Actors.back()->mesh;
            assert(editor.editorWorld_->GetScene().Actors.size() == 5);
            assert(dropped->mesh->materials[0].baseColor == Material().baseColor);

            std::ofstream(root/"External/browser-sidecars.obj") << "mtllib browser-sidecars.mtl\n" << triangle;
            std::ofstream(root/"External/browser-sidecars.mtl") << "newmtl sample\nKd .2 .3 .4\nmap_Kd "
                << (root/"outside.png").generic_u8string() << "\nmap_Kd missing.png\n";
            std::ofstream("Content/missing.png") << "unrelated";
            fs::path browserImport;
            assert(editor.ImportContentAsset(root/"External/browser-sidecars.obj", {}, browserImport));
            const auto browserPath = (fs::path("Content") / browserImport).string();
            auto checkBrowserMaterial = [&] {
                const auto* resolved = UMesh::Resolve(browserPath);
                assert(resolved && resolved->materials[0].baseColor.r < .5f && resolved->materials[0].diffuseTexPath.empty());
            };
            checkBrowserMaterial();
            for (const auto* name : {"drop-sidecars.obj", "browser-sidecars.obj", "browser-sidecars.mtl"})
                assert(fs::remove(root/"External"/name));
            UMesh::InvalidateResolved(browserPath);
            UMesh::InvalidateResolved(dropped->meshRef);
            checkBrowserMaterial();
            assert(UMesh::Resolve(dropped->meshRef)->materials[0].baseColor == Material().baseColor);
            for (const auto* name : {"drop-sidecars.obj", "browser-sidecars.obj", "browser-sidecars.mtl", "missing.mtl", "missing.png"})
                assert(fs::remove(fs::path("Content")/name));

            std::ofstream(root/"External/rollback.mtl") << "newmtl sample\nKd 1 1 1\n";
            std::ofstream(root/"External/rollback.obj") << "mtllib rollback.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl sample\nf 1 2 3\n";
            const auto importedBeforeReplacement = dropped->meshRef;
            const auto historyBeforeReplacement = editor.undoStack_;
            const auto revisionBeforeReplacement = editor.revision_;
            std::ofstream(root/"External/corrupt.obj") << "not a mesh\n";
            std::ofstream(root/"External/wrong-type.png", std::ios::binary) << "PNG";
            assert(!editor.ReplaceMeshFromAsset(*dropped, root/"External/corrupt.obj"));
            assert(!editor.ReplaceMeshFromAsset(*dropped, root/"External/wrong-type.png"));
            assert(!editor.ReplaceMeshFromAsset(*dropped, root/"External/conflict.obj"));
            assert(editor.cbStatus_.find("different OBJ sidecar") != std::string::npos);
            assert(!editor.ImportContentAsset(root/"External/corrupt.obj", {}, browserImport));
            assert(!fs::exists("Content/corrupt.obj") && !fs::exists("Content/wrong-type.png") && !fs::exists("Content/conflict.obj"));
            assert(dropped->meshRef == importedBeforeReplacement && editor.undoStack_ == historyBeforeReplacement && editor.revision_ == revisionBeforeReplacement);
            editor.editorWorld_->Spawn(new AThrowingActor());
            assert(!editor.ReplaceMeshFromAsset(*dropped, root/"External/rollback.obj"));
            assert(!fs::exists("Content/rollback.obj") && !fs::exists("Content/rollback.mtl"));
            assert(dropped->meshRef == importedBeforeReplacement && editor.undoStack_ == historyBeforeReplacement && editor.revision_ == revisionBeforeReplacement);
            drop(root/"External/rollback.obj");
            assert(!fs::exists("Content/rollback.obj") && !fs::exists("Content/rollback.mtl") && editor.cbStatus_.find("snapshot")!=std::string::npos);
            fs::remove(root/"outside.mtl"); fs::remove(root/"outside.png"); fs::remove(root/"External/strict.obj"); fs::remove(root/"External/strict.mtl");
            fs::remove(root/"External/rollback.obj"); fs::remove(root/"External/rollback.mtl");
            fs::remove(root/"External/corrupt.obj"); fs::remove(root/"External/wrong-type.png");
            fs::current_path(previous);
            fs::remove(root/"Project/Content/model.mtl"); fs::remove(root/"External/model.mtl"); fs::remove(root/"Project/Content/model.obj"); fs::remove(root/"Project/Content/model_1.obj"); fs::remove(root/"Project/Content/model_2.obj"); fs::remove(root/"Project/Content/shared.mtl"); fs::remove(root/"Project/Content/unicode.obj"); fs::remove(root/"Project/Content/invalid.obj"); fs::remove(root/"Project/Content"); fs::remove(root/"Project");
            fs::remove(unicodeFolder/"unicode.obj"); fs::remove(unicodeFolder);
            fs::remove(root/"External/model.obj"); fs::remove(root/"External/conflict.obj"); fs::remove(root/"External/invalid.obj"); fs::remove(root/"External/shared.mtl"); fs::remove(root/"External"); fs::remove(root);
        }
        {
            namespace fs=std::filesystem;
            const auto previous=fs::current_path();
            const auto root=fs::temp_directory_path() / ("editor-snap-duplicate-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(root/"Content"); fs::current_path(root);
            std::ofstream("Content/Item.world") << "fixture";
            EditorEngine editor; editor.contentDir_="Content";
            std::snprintf(editor.cbSearch_,sizeof(editor.cbSearch_),"Item"); editor.cbFilter_=1;
            editor.DuplicateContentAsset("Item.world");
            assert(editor.cbSelected_==editor.cbRenamePath_ && editor.cbSelected_!="Item.world" && fs::exists(fs::u8path("Content")/fs::u8path(editor.cbSelected_)));
            assert(editor.cbRenameFocus_ && editor.cbRescan_);
            assert(editor.cbSearch_[0]=='\0' && editor.cbFilter_==0);
            editor.translationSnap_=true; editor.rotationSnap_=true; editor.scaleSnap_=true;
            editor.translationSnapStep_=5.f; editor.rotationSnapStep_=30.f; editor.scaleSnapStep_=.25f; editor.SaveSnapSettings();
            EditorEngine loaded; loaded.LoadSnapSettings();
            assert(loaded.translationSnap_ && loaded.rotationSnap_ && loaded.scaleSnap_ && loaded.translationSnapStep_==5.f && loaded.rotationSnapStep_==30.f && loaded.scaleSnapStep_==.25f);
            const auto duplicate=fs::u8path(editor.cbSelected_); fs::current_path(previous);
            fs::remove(root/"Content"/duplicate); fs::remove(root/"Content/Item.world"); fs::remove(root/"Content"); fs::remove(root/"Config/EditorSnap.ini"); fs::remove(root/"Config"); fs::remove(root);
        }
        {
            EditorEngine editor; editor.editorWorld_=new UWorld();
            editor.camEye_={3.f,4.f,5.f}; editor.camYaw_=22.f; editor.camPitch_=-10.f;
            editor.viewportProjection_=1; editor.orthoCenter_={100.f,200.f,300.f};
            ACamera view=editor.PrepareViewportCamera(*editor.editorWorld_,800,600);
            assert(view.orthographic && view.eye!=editor.camEye_);
            assert(!editor.editorWorld_->GetCamera().orthographic && editor.editorWorld_->GetCamera().eye==editor.camEye_);
            std::unique_ptr<UWorld> saved(FWorldSerializer::Load(FWorldSerializer::Save(*editor.editorWorld_)));
            std::unique_ptr<UWorld> pie(editor.CopyWorld(*editor.editorWorld_,true));
            assert(saved && pie && saved->GetCamera().eye==editor.camEye_ && pie->GetCamera().eye==editor.camEye_);
            assert(!saved->GetCamera().orthographic && !pie->GetCamera().orthographic);
            auto* high=new AActor(); high->SetActorLocation({0,4000,0}); editor.editorWorld_->Spawn(high);
            auto* low=new AActor(); low->SetActorLocation({0,-4000,0}); editor.editorWorld_->Spawn(low);
            editor.orthoCenter_={0,0,0};
            view=editor.PrepareViewportCamera(*editor.editorWorld_,800,600);
            assert(view.eye.y>4000.f && view.eye.y-view.farDistance < -4000.f);
        }
        {
            auto mesh=std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(.5f)));
            EditorEngine editor; editor.editorWorld_=new UWorld(); editor.viewportProjection_=1;
            auto* nearActor=new AActor(); auto* nearMesh=&nearActor->AddComponent<UMeshComponent>(); nearMesh->mesh=mesh.get(); nearMesh->MaxDrawDistance=2.f;
            nearMesh->hasMaterialOverride=true; nearMesh->materialOverride.bTessellation=true; nearMesh->materialOverride.displacementMagnitude=40.f; editor.editorWorld_->Spawn(nearActor);
            const ACamera fitted=editor.PrepareViewportCamera(*editor.editorWorld_,101,101);
            assert(fitted.eye.y>40.f && fitted.eye.y-fitted.farDistance < -40.f && fitted.d>.1f);
            auto* farActor=new AActor(); farActor->SetActorLocation({100,4000,0}); editor.editorWorld_->Spawn(farActor);
            ACamera view=editor.PrepareViewportCamera(*editor.editorWorld_,101,101); UMeshComponent* hit=nullptr;
            assert(view.eye.y>4000.f && editor.PickActorAt(view,50,50,101,101,false,&hit) && hit==nearMesh);
        }
        {
            auto shared = std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(1.f)));
            shared->materials.resize(32);
            for (auto& material : shared->materials) material.diffuseTexPath = std::string(96, 'x');
            shared->materials.back().bTessellation = true;
            shared->materials.back().displacementMagnitude = 15.f;
            EditorEngine editor;
            editor.editorWorld_ = new UWorld();
            editor.viewportProjection_ = 1;
            for (int i = 0; i < 256; ++i) {
                auto* actor = new AActor();
                actor->SetActorLocation({float(i), 2.f, 0.f});
                actor->AddComponent<UMeshComponent>().mesh = shared.get();
                editor.editorWorld_->Spawn(actor);
            }
            const auto fitted = [&] { return editor.PrepareViewportCamera(*editor.editorWorld_, 800, 600); };
            const auto before = fitted();
            const auto start = std::chrono::steady_clock::now();
            for (int frame = 0; frame < 50; ++frame) {
                const auto stable = fitted();
                assert(stable.eye == before.eye && stable.farDistance == before.farDistance);
            }
            std::cout << "Orthographic clip fit, 256 shared instances and 32 material slots: "
                      << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 50.0
                      << " ms/frame (camera preparation only)\n";
            shared->materials.back().displacementMagnitude = 25.f;
            const auto changed = fitted();
            assert(std::abs(changed.eye.y - before.eye.y - 10.f) < .001f &&
                   std::abs(changed.farDistance - before.farDistance - 20.f) < .001f);
        }
        {
            namespace fs = std::filesystem;
            const fs::path previous=fs::current_path();
            const fs::path project=fs::temp_directory_path() / ("editor-new-material-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(project / "Content/Assets"); fs::current_path(project);
            std::ofstream("Content/Assets/Material_1.material") << "existing";
            EditorEngine editor; editor.contentDir_="Content"; editor.cbFolder_="Assets";
            editor.NewMaterial();
            assert(fs::exists("Content/Assets/Material_2.material") && editor.cbSelected_=="Assets/Material_2.material" && editor.showMatEditor_);
            editor.showMatEditor_=false; editor.cbFolder_="Missing"; editor.NewMaterial();
            assert(!editor.showMatEditor_ && !editor.cbStatus_.empty());
            fs::current_path(previous);
            fs::remove(project / "Content/Assets/Material_1.material"); fs::remove(project / "Content/Assets/Material_2.material");
            fs::remove(project / "Content/Assets"); fs::remove(project / "Content"); fs::remove(project);
        }
        {
            namespace fs = std::filesystem;
            const auto previous = fs::current_path();
            const auto project = fs::temp_directory_path() / ("editor-material-move-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            const auto root = project / "Content";
            assert(fs::create_directories(root));
            fs::current_path(project);
            const auto original = root / "A.material";
            const auto renamed = root / "B.material";
            Material asset;
            asset.roughness = .25f;
            assert(UMaterial::Save(original.string(), asset));
            EditorEngine editor;
            editor.editorWorld_ = new UWorld();
            editor.contentDir_ = "Content";
            editor.OpenMaterialEditor(original.string());
            auto* actor = new AActor();
            auto* mesh = new UMeshComponent();
            actor->SetMesh(mesh);
            mesh->materialRef = "Content/A.material";
            Material* open = mesh->sharedMaterial = UMaterial::Resolve(mesh->materialRef);
            editor.editorWorld_->Spawn(actor);
            open->roughness = .75f;

            assert(editor.ApplyContentMove("A.material", "B.material"));
            assert(fs::path(editor.matEditPath_).generic_string() == renamed.generic_string());
            assert(UMaterial::Resolve(renamed.string()) == open && mesh->sharedMaterial == open);
            asset.roughness = .5f;
            assert(UMaterial::Save(original.string(), asset));
            assert(UMaterial::Resolve(original.string()) != open);
            assert(editor.SaveMaterialAsset(editor.matEditPath_, *open) == editor.matEditPath_);
            UMaterial::RemapCachedPaths(root, {});
            assert(UMaterial::Resolve(original.string())->roughness == .5f);
            assert(UMaterial::Resolve(renamed.string())->roughness == .75f);

            assert(fs::remove(renamed));
            editor.SaveMaterialAsset(editor.matEditPath_, *open);
            assert(!fs::exists(renamed) && !editor.cbStatus_.empty());
            editor.UpdateMaterialPathsAfterContentChange("B.material", {});
            assert(editor.matEditPath_.empty() && !editor.showMatEditor_);
            assert(UMaterial::Save(renamed.string(), asset));
            assert(UMaterial::Resolve(renamed.string())->roughness == .5f);
            {
                // A failed save must leave the existing asset intact and no temp file behind.
                const auto readBack = [](const fs::path& p) { std::ifstream in(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
                const std::string before = readBack(renamed);
                assert(!before.empty());
                fs::permissions(renamed, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
                Material changed = asset; changed.roughness = .9f;
                assert(!UMaterial::Save(renamed.string(), changed));
                fs::permissions(renamed, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::add);
                assert(readBack(renamed) == before);
                fs::path temp = renamed; temp += L".saving";
                assert(!fs::exists(temp));
                std::ofstream(temp, std::ios::binary) << "another writer's data";
                assert(UMaterial::Save(renamed.string(), changed));
                assert(readBack(renamed) != before);
                assert(readBack(temp) == "another writer's data");

                const auto blocked = root / "Blocked.material";
                assert(fs::create_directory(blocked));
                const auto entryCount = [&] {
                    return std::distance(fs::directory_iterator(root), fs::directory_iterator());
                };
                const auto count = entryCount();
                assert(!UMaterial::Save(blocked.string(), changed));
                assert(entryCount() == count && fs::is_directory(blocked));
                assert(readBack(temp) == "another writer's data");
                assert(fs::remove(temp) && fs::remove(blocked));
            }
            fs::current_path(previous);
            assert(fs::remove(original) && fs::remove(renamed) && fs::remove(root) && fs::remove(project));
        }
        {
            namespace fs = std::filesystem;
            const auto root = fs::temp_directory_path() / ("editor-material-conflict-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            assert(fs::create_directory(root));
            const auto readBack = [](const fs::path& path) {
                std::ifstream file(path, std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(file), {});
            };
            const auto native = root / "Asset.material";
            const auto oldNative = root / "Old.material";
            const auto wavefront = root / "Imported.mtl";
            const auto conversion = root / "Imported.material";
            const auto oldConversion = root / "OldImported.material";
            EditorEngine editor;
            editor.contentDir_ = root.string();
            Material initial;
            initial.roughness = .25f;
            assert(UMaterial::Save(native.string(), initial));
            editor.OpenMaterialEditor(native.string());
            auto* material = UMaterial::Resolve(native.string());
            material->roughness = .75f;
            editor.SaveMaterialAsset(editor.matEditPath_, *material);
            assert(editor.cbStatus_.empty());
            material->roughness = .5f;
            editor.SaveMaterialAsset(editor.matEditPath_, *material);
            assert(editor.cbStatus_.empty());

            // Equal size and timestamp can still identify a different file.
            const auto before = readBack(native);
            auto replacement = before;
            const std::string field = "roughness = ";
            const auto roughness = replacement.find(field);
            assert(roughness != std::string::npos);
            assert(replacement.compare(roughness + field.size(), 3, "0.5") == 0);
            replacement.replace(roughness + field.size(), 3, "0.8");
            const auto stamp = fs::last_write_time(native);
            fs::rename(native, oldNative);
            std::ofstream(native, std::ios::binary) << replacement;
            fs::last_write_time(native, stamp);
            assert(fs::last_write_time(native) == stamp && fs::file_size(native) == fs::file_size(oldNative));
            editor.OpenMaterialEditor(native.string()); // already open
            editor.SaveMaterialAsset(editor.matEditPath_, *material);
            assert(editor.cbStatus_.find("changed on disk") != std::string::npos && readBack(native) == replacement);
            editor.showMatEditor_ = false;

            // Attribute-only opens can see the replacement while its data is locked.
            const HANDLE locked = CreateFileW(native.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            assert(locked != INVALID_HANDLE_VALUE);
            const HANDLE attributes = CreateFileW(native.c_str(), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            assert(attributes != INVALID_HANDLE_VALUE && CloseHandle(attributes));
            editor.OpenMaterialEditor(native.string());
            assert(!editor.showMatEditor_ && editor.cbStatus_.find("could not be read") != std::string::npos);
            assert(UMaterial::Resolve(native.string()) == material && material->roughness == .5f);
            assert(CloseHandle(locked));

            editor.SaveMaterialAsset(editor.matEditPath_, *material);
            assert(editor.cbStatus_.find("changed on disk") != std::string::npos && readBack(native) == replacement);
            editor.OpenMaterialEditor(native.string());
            assert(editor.showMatEditor_ && editor.cbStatus_.empty() &&
                   UMaterial::Resolve(native.string()) == material && material->roughness == .8f);

            std::ofstream(wavefront) << "newmtl Imported\nKd 1 0 0\n";
            const auto sourceText = readBack(wavefront);
            editor.OpenMaterialEditor(wavefront.string());
            auto* imported = UMaterial::Resolve(wavefront.string());
            std::ofstream(conversion, std::ios::binary) << "MaterialFormat = 2\n";
            assert(editor.SaveMaterialAsset(editor.matEditPath_, *imported) == wavefront.string());
            assert(editor.cbStatus_.find("changed on disk") != std::string::npos);
            assert(readBack(conversion) == "MaterialFormat = 2\n" && readBack(wavefront) == sourceText);

            // An existing sibling cannot become an authorized target on a fresh open.
            UMaterial::RemapCachedPaths(wavefront, {});
            editor.showMatEditor_ = false;
            editor.OpenMaterialEditor(wavefront.string());
            assert(!editor.showMatEditor_ && editor.cbStatus_.find("sibling .material already exists") != std::string::npos);
            imported = UMaterial::Resolve(wavefront.string());
            assert(editor.SaveMaterialAsset(wavefront.string(), *imported) == wavefront.string());
            assert(readBack(conversion) == "MaterialFormat = 2\n" && readBack(wavefront) == sourceText);

            assert(fs::remove(conversion));
            editor.OpenMaterialEditor(wavefront.string());
            assert(editor.showMatEditor_ && editor.cbStatus_.empty());
            assert(editor.SaveMaterialAsset(editor.matEditPath_, *imported) == conversion.string());
            editor.showMatEditor_ = false;
            editor.OpenMaterialEditor(wavefront.string());
            assert(editor.showMatEditor_ && editor.SaveMaterialAsset(editor.matEditPath_, *imported) == conversion.string());
            assert(editor.cbStatus_.empty() && readBack(wavefront) == sourceText);

            fs::rename(conversion, oldConversion);
            fs::copy_file(oldConversion, conversion);
            fs::last_write_time(conversion, fs::last_write_time(oldConversion));
            assert(editor.SaveMaterialAsset(editor.matEditPath_, *imported) == wavefront.string());
            assert(editor.cbStatus_.find("changed on disk") != std::string::npos &&
                   readBack(conversion) == readBack(oldConversion));
            editor.showMatEditor_ = false;
            editor.OpenMaterialEditor(wavefront.string());
            assert(!editor.showMatEditor_ && editor.cbStatus_.find("sibling .material already exists") != std::string::npos);
            assert(readBack(conversion) == readBack(oldConversion) && readBack(wavefront) == sourceText);
            UMaterial::RemapCachedPaths(root, {});
            for (const auto& path : {native, oldNative, wavefront, conversion, oldConversion}) assert(fs::remove(path));
            assert(fs::remove(root));
        }
        {
            namespace fs = std::filesystem;
            const fs::path previous=fs::current_path();
            const fs::path project=fs::temp_directory_path() / ("editor-mesh-remap-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(project / "Content/Assets"); fs::create_directories(project / "Content/Already/Assets");
            std::ofstream(project / "Content/Assets/mesh.obj") << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
            std::ofstream(project / "Content/Assets/mat.material") << "MaterialFormat = 2\n";
            fs::current_path(project);
            EditorEngine editor; editor.editorWorld_=new UWorld(); editor.contentDir_=(project / "Content").string();
            auto* actor=new AActor(); auto* mesh=new UMeshComponent(); actor->SetMesh(mesh);
            mesh->meshRef="Content/Assets/mesh.obj"; mesh->materialRef="Content/Assets/mat.material";
            editor.editorWorld_->Spawn(actor);
            assert(!editor.ApplyContentMove("Assets","Already/Assets"));
            assert(fs::exists(project / "Content/Assets/mesh.obj") && mesh->meshRef=="Content/Assets/mesh.obj");
            assert(editor.ApplyContentMove("Assets","Renamed"));
            assert(fs::path(mesh->meshRef).generic_string()=="Content/Renamed/mesh.obj" && fs::path(mesh->materialRef).generic_string()=="Content/Renamed/mat.material");
            fs::current_path(previous);
            fs::remove(project / "Content/Renamed/mesh.obj"); fs::remove(project / "Content/Renamed/mat.material"); fs::remove(project / "Content/Renamed");
            fs::remove(project / "Content/Already/Assets"); fs::remove(project / "Content/Already"); fs::remove(project / "Content"); fs::remove(project);
        }
        {
            EditorEngine editor; editor.editorWorld_=new UWorld();
            auto* actor=new AActor(); actor->SetMesh(new UMeshComponent()); editor.editorWorld_->Spawn(actor);
            editor.detailsDisplayedActor_=actor; editor.detailSelectedComponent_=actor->mesh; editor.detailComp_=EditorEngine::DetailMesh;
            editor.SetEditorWorld(new UWorld(),"Other");
            assert(!editor.detailSelectedComponent_ && !editor.detailsDisplayedActor_);
        }
        {
            EditorEngine editor; editor.editorWorld_=new UWorld();
            auto* actor=new ANamedDefaultMesh(); editor.editorWorld_->Spawn(actor);
            assert(!editor.RemoveEditorComponent(*actor, actor->builtin));
            assert(actor->mesh==actor->builtin && editor.undoStack_.empty());
            assert(!actor->RemoveEditableComponent(actor->builtin));
        }
        {
            namespace fs = std::filesystem;
            const fs::path project = fs::temp_directory_path() / ("editor-recent-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(project / "Content");
            std::ofstream(project / "Content/First.world") << "first";
            std::ofstream(project / "Content/Second.world") << "second";
            EditorEngine editor; editor.contentDir_=(project / "Content").string();
            editor.RememberRecentWorld("First"); editor.RememberRecentWorld("Second"); editor.RememberRecentWorld("First");
            assert((editor.recentWorlds_==std::vector<std::string>{"First","Second"}));
            fs::remove(project / "Content/Second.world"); editor.LoadRecentWorlds();
            assert((editor.recentWorlds_==std::vector<std::string>{"First"}));
            fs::remove(project / "Content/First.world"); fs::remove(project / "Content");
            fs::remove(project / "Config/EditorRecentWorlds.txt"); fs::remove(project / "Config"); fs::remove(project);
        }
        {
            namespace fs = std::filesystem;
            const fs::path previous = fs::current_path();
            const fs::path project = fs::temp_directory_path() / ("editor-settings-remap-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(project / "Content/Scripts"); fs::create_directories(project / "Content/Worlds");
            fs::create_directories(project / "Setting"); fs::create_directories(project / "Config");
            std::ofstream(project / "Content/Scripts/Old.lua") << "return {}";
            std::ofstream(project / "Content/Worlds/Old.world") << "world";
            std::ofstream(project / "Setting/DefaultEngine.ini") << "[Startup]\nDefaultWorld=Worlds/Old\n[Render]\nRayTracingBackend=KeepThis\nCustomKey=Untouched\n";
            std::ofstream(project / "Config/GameSettings.ini") << "[ScriptSubsystems]\nScripts=Scripts/Old.lua\n";
            fs::current_path(project);
            EditorEngine editor; editor.editorWorld_ = new UWorld(); editor.contentDir_ = (project / "Content").string();
            editor.undoStack_.push_back("preserved"); editor.undoRevisions_.push_back(0);
            assert(editor.ApplyContentMove("Scripts/Old.lua", "Scripts/New.lua"));
            assert(editor.undoStack_.size()==1 && editor.undoStack_.back()=="preserved");
            assert(UScriptWorldSubsystem::LoadSettings() == std::vector<std::string>{"Scripts/New.lua"});
            editor.recentWorlds_={"Worlds/Old"};
            const bool renamedWorld=editor.ApplyContentMove("Worlds/Old.world", "Worlds/New.world");
            if (!renamedWorld) std::cerr << "world remap failed: " << editor.cbStatus_ << '\n';
            assert(renamedWorld);
            assert(editor.recentWorlds_==std::vector<std::string>{"Worlds/New"});
            FIniFile settings; assert(settings.LoadFromFile("Setting/DefaultEngine.ini"));
            assert(settings.GetString("Startup", "DefaultWorld", "") == "Worlds/New");
            assert(settings.GetString("Render", "RayTracingBackend", "") == "KeepThis" && settings.GetString("Render", "CustomKey", "") == "Untouched");
            fs::create_directories(project / "Content/Worlds/Folder"); fs::create_directories(project / "Content/Worlds/Destination");
            std::ofstream(project / "Content/Worlds/Folder/Fail.world") << "world";
            std::string settingError;
            assert(SaveEditorStartupWorldOnly(project / "Setting/DefaultEngine.ini","Worlds/Folder/Fail",settingError));
            const auto ini=project / "Setting/DefaultEngine.ini";
            const DWORD attributes=GetFileAttributesW(ini.c_str()); assert(attributes!=INVALID_FILE_ATTRIBUTES);
            assert(SetFileAttributesW(ini.c_str(),attributes | FILE_ATTRIBUTE_READONLY));
            const bool moved=editor.ApplyContentMove("Worlds/Folder","Worlds/Destination/Folder");
            assert(SetFileAttributesW(ini.c_str(),attributes));
            assert(!moved && fs::exists(project / "Content/Worlds/Folder/Fail.world") && !fs::exists(project / "Content/Worlds/Destination/Folder"));
            fs::current_path(previous);
            fs::remove(project / "Content/Scripts/New.lua"); fs::remove(project / "Content/Scripts");
            fs::remove(project / "Content/Worlds/New.world"); fs::remove(project / "Content/Worlds/Folder/Fail.world");
            fs::remove(project / "Content/Worlds/Folder"); fs::remove(project / "Content/Worlds/Destination"); fs::remove(project / "Content/Worlds"); fs::remove(project / "Content");
            fs::remove(project / "Setting/DefaultEngine.ini"); fs::remove(project / "Setting");
            fs::remove(project / "Config/GameSettings.ini"); fs::remove(project / "Config/EditorRecentWorlds.txt"); fs::remove(project / "Config"); fs::remove(project);
        }
        {
            namespace fs = std::filesystem;
            const fs::path dir = fs::temp_directory_path() / ("editor-remap-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(dir / "Scripts");
            std::ofstream(dir / "Scripts/UniqueRemapActor.lua") << "return {}";
            std::ofstream(dir / "Other.world") << "WorldFormat = 3\n[Actor]\nType = Actor\n[Component]\nType = Script\nScript = Content/Scripts/UniqueRemapActor.lua\n";
            const auto previous=fs::current_path(); fs::current_path(dir);
            EditorEngine editor; editor.editorWorld_ = new UWorld(); editor.contentDir_ = dir.string();
            auto* actor = new AActor(); actor->name = "Scripted";
            auto& script = actor->AddComponent<UScriptComponent>();
            script.SetScriptPath("Content/Scripts/UniqueRemapActor.lua"); script.EditProperties()["Speed"] = 2.0;
            editor.editorWorld_->Spawn(actor);
            const auto references = editor.FindContentReferences("Scripts/UniqueRemapActor.lua");
            assert(std::find(references.begin(), references.end(), "World: Other.world") != references.end());
            assert(editor.ApplyContentMove("Scripts/UniqueRemapActor.lua", "Scripts/UniqueRemapRenamed.lua"));
            assert(fs::exists(dir / "Scripts/UniqueRemapRenamed.lua") && script.ScriptPath() == fs::path("Content/Scripts/UniqueRemapRenamed.lua"));
            assert(std::get<double>(script.Properties().at("Speed")) == 2.0);
            fs::current_path(previous);
            fs::remove(dir / "Scripts/UniqueRemapRenamed.lua"); fs::remove(dir / "Scripts"); fs::remove(dir / "Other.world"); fs::remove(dir);
        }
        {
            EditorEngine editor; editor.editorWorld_ = new UWorld();
            auto* actor = new AActor(); actor->name = "Components";
            auto& pivot = actor->AddComponent<USceneComponent>(); pivot.name = "Pivot"; pivot.AttachTo(actor->RootComponent); pivot.SetRelativeLocation({2,0,0});
            auto& child = actor->AddComponent<USceneComponent>(); child.name = "Child"; child.AttachTo(&pivot); child.SetRelativeLocation({3,0,0});
            editor.editorWorld_->Spawn(actor);
            const auto before = child.GetWorldLocation();
            assert(editor.RemoveEditorComponent(*actor, &pivot));
            assert(child.attachParent == actor->RootComponent && glm::length(child.GetWorldLocation()-before) < .001f);
            assert(editor.undoStack_.size() == 1);
            editor.Undo(); assert(editor.editorWorld_->GetScene().Actors[0]->Components().size() == 3);
        }
        {
            EditorEngine editor; editor.editorWorld_ = new UWorld();
            auto* actor = new AActor(); actor->name = "Collider"; actor->SetPhysics(new UBoxComponent());
            editor.editorWorld_->Spawn(actor); assert(actor->RootComponent == actor->physics);
            assert(editor.RemoveEditorComponent(*actor, actor->physics));
            assert(!actor->physics && actor->RootComponent && actor->RootComponent->name == "DefaultSceneRoot");
        }
        {
            EditorEngine editor; editor.editorWorld_ = new UWorld();
            editor.hasWorldPath_ = false;
            assert(!editor.SaveWorld() && editor.worldPathDialog_);
            editor.worldPathDialog_ = false;
            editor.revision_ = 7; editor.savedRevision_ = 7;
            editor.RequestWorldAction(EditorEngine::EWorldRequest::New);
            assert(editor.pendingWorldRequest_ == EditorEngine::EWorldRequest::None && editor.worldPathDialog_);
            editor.worldPathDialog_ = false; editor.revision_ = 8;
            editor.RequestWorldAction(EditorEngine::EWorldRequest::New);
            assert(editor.pendingWorldRequest_ == EditorEngine::EWorldRequest::New && !editor.worldPathDialog_);
        }
        {
            namespace fs = std::filesystem;
            const fs::path dir = fs::temp_directory_path() / ("editor-save-world-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(dir);
            EditorEngine editor; editor.editorWorld_ = new UWorld(); editor.contentDir_ = dir.string();
            assert(!editor.WriteWorldTo("Missing/World"));
            std::ofstream(dir / "Existing.world") << "old";
            assert(editor.WriteWorldTo("Existing"));
            std::ifstream saved(dir / "Existing.world"); std::string content((std::istreambuf_iterator<char>(saved)), {});
            assert(content != "old" && editor.worldName_ == "Existing" && editor.hasWorldPath_);
            saved.close(); fs::remove(dir / "Existing.world"); fs::remove(dir);
        }
        {
            namespace fs = std::filesystem;
            const fs::path dir = fs::temp_directory_path() / ("editor-external-world-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(dir / "Content");
            UWorld external; assert(FWorldSerializer::SaveToFile(external, (dir / "Same.world").string().c_str()));
            std::ofstream(dir / "Content/Same.world") << "existing";
            EditorEngine editor; editor.editorWorld_ = new UWorld(); editor.contentDir_ = (dir / "Content").string();
            editor.LoadWorld((dir / "Same.world").string());
            assert(!editor.hasWorldPath_ && !editor.SaveWorld() && editor.worldPathDialog_);
            std::ifstream existing(dir / "Content/Same.world"); std::string body((std::istreambuf_iterator<char>(existing)), {});
            assert(body == "existing"); existing.close();
            fs::remove(dir / "Content/Same.world"); fs::remove(dir / "Content"); fs::remove(dir / "Same.world"); fs::remove(dir);
        }
        {
            EditorEngine editor; editor.editorWorld_ = new UWorld();
            auto* parent = new AActor(); parent->name = "Parent";
            auto* child = new AActor(); child->name = "Child";
            editor.editorWorld_->Spawn(parent); editor.editorWorld_->Spawn(child);
            child->RootComponent->AttachTo(parent->RootComponent);
            editor.actorNames_ = {"Parent", "Child"}; editor.selected_ = 1;
            editor.clipboard_ = "unchanged";
            editor.DuplicateSelected();
            auto& actors = editor.editorWorld_->GetScene().Actors;
            assert(actors.size() == 3 && actors.back()->name == "Child_1" && actors.back()->RootComponent->attachParent == parent->RootComponent);
            assert(editor.selected_ == 2 && editor.undoStack_.size() == 1 && editor.clipboard_ == "unchanged");
            editor.Undo(); assert(editor.editorWorld_->GetScene().Actors.size() == 2);
        }
        {
            namespace fs = std::filesystem;
            const fs::path dir = fs::temp_directory_path() / ("editor-unicode-world-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(dir);
            const fs::path path = dir / fs::path(L"\ud55c\uae00.world");
            UWorld initial; assert(FWorldSerializer::SaveToFile(initial, path));
            EditorEngine editor; editor.editorWorld_ = new UWorld(); editor.contentDir_ = dir.string();
            editor.revision_=1; editor.savedRevision_=0;
            editor.RequestWorldAction(EditorEngine::EWorldRequest::Open,path);
            assert(editor.pendingWorldPath_==path);
            editor.ExecuteWorldAction();
            assert(editor.worldName_ == fs::path(L"\ud55c\uae00").generic_u8string());
            const bool saved = editor.SaveWorld();
            if (!saved) std::cerr << "unicode save failed: " << editor.cbStatus_ << " hasPath=" << editor.hasWorldPath_ << " dialog=" << editor.worldPathDialog_ << '\n';
            assert(saved); assert(fs::exists(path));
            fs::remove(path); fs::remove(dir);
        }
        {
            EditorEngine editor; editor.editorWorld_ = new UWorld();
            auto* parent = new AActor(); parent->name = "parent";
            parent->SetActorLocation({3, 2, -1}); parent->SetActorRotation({0, 30, 0}); parent->SetActorScale({2, 2, 2});
            auto* child = new AActor(); child->name = "child";
            child->SetActorLocation({1, 4, 2}); child->SetActorRotation({10, 20, 30}); child->SetActorScale({1, 1, 1});
            editor.editorWorld_->Spawn(parent); editor.editorWorld_->Spawn(child);
            const glm::mat4 before = child->RootComponent->GetWorldMatrix();
            auto unchanged = [&] { const auto& after = child->RootComponent->GetWorldMatrix();
                for (int c=0;c<4;++c) for (int r=0;r<4;++r) assert(std::abs(before[c][r]-after[c][r]) < 0.002f); };
            editor.SetActorParent(child, parent); assert(child->RootComponent->attachParent == parent->RootComponent); unchanged();
            editor.SetActorParent(child, nullptr); assert(!child->RootComponent->attachParent); unchanged();
        }
        {
            int owner=0; FActorFactory::Register("NamedDefaultMesh",[]()->AActor* { return new ANamedDefaultMesh; },&owner);
            UWorld world; auto* actor=new ANamedDefaultMesh(); actor->builtin->meshRef="Sphere 2 16 8"; actor->builtin->mesh=UMesh::Resolve(actor->builtin->meshRef); UMesh* expected=actor->builtin->mesh; world.Spawn(actor);
            auto text=FWorldSerializer::Save(world); std::unique_ptr<UWorld> copy(FWorldSerializer::LoadForReload(text));
            auto* loaded=dynamic_cast<ANamedDefaultMesh*>(copy->GetScene().Actors[0]); assert(loaded && loaded->builtin->meshRef=="Sphere 2 16 8" && loaded->builtin->mesh==expected);
            actor->builtin->meshRef.clear(); actor->builtin->mesh=nullptr; copy.reset(FWorldSerializer::LoadForReload(FWorldSerializer::Save(world)));
            loaded=dynamic_cast<ANamedDefaultMesh*>(copy->GetScene().Actors[0]); assert(loaded && loaded->builtin->meshRef.empty() && !loaded->builtin->mesh);
            const auto start=text.find("Mesh = Sphere 2 16 8\n"); assert(start!=std::string::npos); text.erase(start,std::string("Mesh = Sphere 2 16 8\n").size());
            copy.reset(FWorldSerializer::LoadForReload(text)); loaded=dynamic_cast<ANamedDefaultMesh*>(copy->GetScene().Actors[0]);
            assert(loaded && loaded->builtin->meshRef=="Cube 1 1 1" && loaded->builtin->mesh==UMesh::Resolve("Cube 1 1 1"));
            copy.reset(); FActorFactory::UnregisterModule(&owner);
        }
        {
            int owner=0; FActorFactory::Register("ProxyThrowActor",[]()->AActor* { return new AProxyThrowActor; },&owner);
            FComponentFactory::Register("ProxyThrowComponent",[]()->UActorComponent* { return new FProxyThrowComponent; },&owner);
            EditorEngine editor; editor.editorWorld_=new UWorld(); auto* existing=new AActor(); existing->name="existing"; editor.editorWorld_->Spawn(existing); editor.AttachRenderScene(editor.editorWorld_);
            auto* scene=editor.editorWorld_->GetRenderScene(); FlushRenderingCommands(); const auto initialProxies=scene->Proxies.size();
            editor.undoStack_={FWorldSerializer::Save(*editor.editorWorld_)}; editor.undoRevisions_={1}; editor.redoStack_=editor.undoStack_; editor.redoRevisions_={2}; editor.revision_=3;
            { UWorld source; source.Spawn(new AProxyThrowActor()); editor.clipboard_=FWorldSerializer::Save(source); }
            FProxyThrowComponent::fail=true;
            assert(!editor.AddActor("ProxyThrowActor","failed",true)); FlushRenderingCommands();
            assert(AProxyThrowActor::live==0 && editor.editorWorld_->GetScene().Actors.size()==1 && scene->Proxies.size()==initialProxies);
            const auto count=existing->Components().size(); assert(!editor.AttachGameComponent(*existing,"ProxyThrowComponent")); FlushRenderingCommands();
            assert(existing->Components().size()==count && scene->Proxies.size()==initialProxies && editor.undoStack_.size()==1 && editor.redoStack_.size()==1 && editor.revision_==3);
            editor.PasteClipboard(); FlushRenderingCommands();
            assert(AProxyThrowActor::live==0 && editor.editorWorld_->GetScene().Actors.size()==1 && scene->Proxies.size()==initialProxies && editor.undoStack_.size()==1 && editor.redoStack_.size()==1 && editor.revision_==3);

            FProxyThrowComponent::fail = false;
            auto* source = new AProxyThrowActor();
            source->name = "Duplicate source";
            source->RootComponent->AttachTo(existing->RootComponent);
            editor.editorWorld_->Spawn(source);
            editor.RebuildActorNames();
            editor.SetSelection(1);
            editor.savedRevision_ = editor.revision_;
            editor.nextRevision_ = 4;
            FlushRenderingCommands();
            const auto names = editor.actorNames_;
            const auto children = existing->RootComponent->children;
            const auto undo = editor.undoStack_;
            const auto redo = editor.redoStack_;
            const auto proxyCount = scene->Proxies.size();
            FProxyThrowComponent::fail = true;
            editor.DuplicateSelected();
            FlushRenderingCommands();
            assert(AProxyThrowActor::live == 1 && editor.editorWorld_->GetScene().Actors.size() == 2);
            assert(existing->RootComponent->children == children && scene->Proxies.size() == proxyCount);
            assert(editor.undoStack_ == undo && editor.undoRevisions_ == std::vector<uint64_t>{1});
            assert(editor.redoStack_ == redo && editor.redoRevisions_ == std::vector<uint64_t>{2});
            assert(editor.revision_ == 3 && editor.savedRevision_ == 3 && editor.nextRevision_ == 4);
            assert(editor.actorNames_ == names && editor.selected_ == 1 && editor.cbStatus_.find("proxy failure") != std::string::npos);
            FProxyThrowComponent::fail=false; FComponentFactory::UnregisterModule(&owner); FActorFactory::UnregisterModule(&owner);
        }
        {
            int owner=0; FActorFactory::Register("WideAttachment",[]()->AActor* { return new AWideAttachment; },&owner);
            UWorld world; auto* actor=new AWideAttachment(); world.Spawn(actor);
            auto* pivot=dynamic_cast<USceneComponent*>(actor->Components()[1].get());
            actor->RootComponent->children.clear(); actor->RootComponent->children.push_back(pivot);
            for(size_t i=2;i<actor->Components().size();++i) { auto* child=dynamic_cast<USceneComponent*>(actor->Components()[i].get()); child->attachParent=pivot; pivot->children.push_back(child); }
            const auto text=FWorldSerializer::Save(world); std::size_t visits=0, matches=0; FWorldSerializer::SetAttachmentVisitCounterForTest(&visits); FWorldSerializer::SetComponentMatchVisitCounterForTest(&matches);
            std::unique_ptr<UWorld> copy(FWorldSerializer::Load(text)); FWorldSerializer::SetAttachmentVisitCounterForTest(nullptr); FWorldSerializer::SetComponentMatchVisitCounterForTest(nullptr);
            auto* restored=copy->GetScene().Actors[0]; auto* loadedPivot=dynamic_cast<USceneComponent*>(restored->Components()[1].get());
            assert(visits<=650 && matches<2500 && loadedPivot->children.size()==600);
            for(auto* child:loadedPivot->children) assert(child->attachParent==loadedPivot);
            copy.reset(); FActorFactory::UnregisterModule(&owner);
        }
        {
            EditorEngine editor; editor.editorWorld_=new UWorld(); auto* actor=new AActor();
            auto& script=actor->AddComponent<UScriptComponent>(); script.EditProperties()["Speed"]=1.0; editor.editorWorld_->Spawn(actor);
            const auto dir=std::filesystem::temp_directory_path()/("goldfish-r5-save-gesture-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())); std::filesystem::create_directories(dir);
            editor.contentDir_=dir.string(); editor.worldName_="Gesture"; editor.hasWorldPath_=true;
            assert(editor.SetScriptOverride(script,"Speed",2.0,123)); editor.SaveWorld(); assert(editor.savedRevision_==editor.revision_);
            assert(editor.SetScriptOverride(script,"Speed",3.0,123)); assert(editor.savedRevision_!=editor.revision_);
            editor.Undo(); auto* restored=editor.editorWorld_->GetScene().Actors[0]->FindComponent<UScriptComponent>();
            assert(restored && std::get<double>(restored->Properties().at("Speed"))==2.0 && editor.savedRevision_==editor.revision_);
            std::filesystem::remove(dir/"Gesture.world"); std::filesystem::remove(dir);
        }
        {
            EditorEngine editor; editor.editorWorld_=new UWorld();
            const auto empty=FWorldSerializer::Save(*editor.editorWorld_); auto* actor=new AActor();
            auto& script=actor->AddComponent<UScriptComponent>(); script.EditProperties()["Speed"]=1.0; editor.editorWorld_->Spawn(actor);
            editor.undoStack_.push_back(empty); editor.undoRevisions_.push_back(1); editor.revision_=2; editor.nextRevision_=3;
            for(int i=0;i<100;++i) assert(editor.SetScriptOverride(script,"Speed",double(i+2),123));
            assert(!editor.SetScriptOverride(script,"Speed",std::numeric_limits<double>::infinity(),123));
            assert(editor.undoStack_.size()==2 && std::get<double>(script.Properties().at("Speed"))==101.0);
            editor.Undo(); auto* restored=editor.editorWorld_->GetScene().Actors[0]->FindComponent<UScriptComponent>();
            assert(restored && std::get<double>(restored->Properties().at("Speed"))==1.0 && editor.undoStack_.size()==1);
            editor.Undo(); assert(editor.editorWorld_->GetScene().Actors.empty());
        }
        {
            UWorld world; auto* first=new AActor(); first->name="Duplicate"; world.Spawn(first);
            auto* second=new AActor(); second->name="Duplicate"; world.Spawn(second);
            auto* child=new AActor(); child->name="Child"; world.Spawn(child); child->RootComponent->AttachTo(second->RootComponent);
            auto& actors=world.GetScene().Actors; actors.insert(actors.begin()+1,nullptr);
            auto text=FWorldSerializer::Save(world); actors.erase(actors.begin()+1);
            std::unique_ptr<UWorld> copy(FWorldSerializer::Load(text));
            assert(copy->GetScene().Actors.size()==3 && copy->GetScene().Actors[2]->RootComponent->attachParent==copy->GetScene().Actors[1]->RootComponent);
        }
        {
            constexpr int count=700; UWorld world; AActor* parent=nullptr;
            for(int i=0;i<count;++i) { auto* actor=new AActor(); actor->name="Chain"+std::to_string(i); world.Spawn(actor);
                actor->RootComponent->relLocation={1,0,0}; if(parent) { actor->RootComponent->attachParent=parent->RootComponent; parent->RootComponent->children.push_back(actor->RootComponent); } parent=actor; }
            const auto text=FWorldSerializer::Save(world); USceneComponent::s_recomputeCount=0;
            std::unique_ptr<UWorld> copy(FWorldSerializer::Load(text));
            assert(copy && copy->GetScene().Actors.size()==count && USceneComponent::s_recomputeCount<20*count);
            assert(copy->GetScene().Actors.back()->RootComponent->GetWorldLocation().x==float(count));
        }
        {
            ImGui::CreateContext(); auto& io=ImGui::GetIO(); io.IniFilename=nullptr; io.DisplaySize={400,300}; io.DeltaTime=1.f/60.f;
            unsigned char* pixels=nullptr; int w=0,h=0; io.Fonts->GetTexDataAsRGBA32(&pixels,&w,&h);
            io.MousePos={80,80};
            for (int frame=0; frame<2; ++frame) {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize({300,250});
                ImGui::Begin("PIE viewport",nullptr,ImGuiWindowFlags_NoDecoration); ImGui::End();
                ImGui::SetNextWindowPos({305,0}); ImGui::SetNextWindowSize({95,250});
                ImGui::Begin("Editor panel",nullptr,ImGuiWindowFlags_NoDecoration); ImGui::End();
                ImGui::EndFrame();
            }
            ImGui::NewFrame();
            {
                EditorEngine editor; editor.playing_=true; editor.viewportFocused_=true; editor.viewportAcceptsPointer_=true;
                editor.viewportImageValid_=true; editor.viewportImageWindow_=ImGui::FindWindowByName("PIE viewport");
                ImGui::FocusWindow(editor.viewportImageWindow_);
                editor.viewportImageX_=0; editor.viewportImageY_=0; editor.viewportWidth_=300; editor.viewportHeight_=250;
                editor.WidgetApp().SetViewportRect({0,0},{300,250}); UWorld world;
                auto deliver=[&](FInputSnapshot input) {
                    FInputStateTestAccess::SetEdges(input.world,input.edges);
                    for(const auto& edge:input.edges) if(edge.mouse && edge.code==0) (edge.pressed?input.pressed:input.released)[0]=true;
                    editor.FilterWidgetInput(input); auto routed=editor.WidgetApp().RouteInput(input);
                    editor.FilterWorldInput(routed.world); world.SetInput(routed.world);
                };
                FInputSnapshot click; click.cursor={80,80}; click.edges={{true,0,true,0,{80,80}},{true,0,false,0,{80,80}}}; deliver(click);
                assert(world.GetInput().MousePressed(0));
                click.cursor={350,10}; deliver(click); assert(world.GetInput().MousePressed(0)); click.cursor={80,80};
                auto panel=std::make_shared<UCanvasPanel>(); auto button=std::make_shared<UButton>(); FCanvasSlot slot; slot.offsets={60,60,50,50}; panel->AddChild(button,slot); editor.WidgetApp().AddToViewport(panel);
                deliver(click); assert(!world.GetInput().MousePressed(0));
                editor.WidgetApp().ClearViewport(); click.cursor={10,10}; click.edges={{true,0,true,0,{10,10}},{true,0,false,0,{10,10}}}; deliver(click);
                assert(!world.GetInput().MousePressed(0));
                auto edit=std::make_shared<UEditableText>(); editor.WidgetApp().AddToViewport(edit); editor.WidgetApp().SetFocus(edit.get());
                FInputSnapshot mixed; mixed.cursor={350,10}; mixed.chars={'x'}; mixed.edges={{false,'x',false,0,{80,80},true},{true,0,true,0,{350,10}},{true,0,false,0,{350,10}}}; deliver(mixed);
                assert(edit->text=="x" && !world.GetInput().MousePressed(0));
                editor.WidgetApp().ClearViewport();
                FInputSnapshot keyHeld; keyHeld.cursor={80,80}; FInputStateTestAccess::SetKey(keyHeld.world,GLFW_KEY_A,true); io.WantTextInput=true; deliver(keyHeld); assert(!world.GetInput().Key(GLFW_KEY_A)); io.WantTextInput=false;
                FInputSnapshot heldOutside; heldOutside.cursor={350,10}; FInputStateTestAccess::SetMouse(heldOutside.world,0,true);
                heldOutside.edges={{false,GLFW_KEY_A,true,0,{80,80}}}; deliver(heldOutside);
                assert(!world.GetInput().MouseButton(0) && world.GetInput().KeyPressed(GLFW_KEY_A));
                FInputSnapshot side; side.cursor={350,10}; FInputStateTestAccess::SetMouse(side.world,4,true);
                side.edges={{true,4,true,0,{350,10}},{true,4,false,0,{350,10}}}; deliver(side);
                assert(!world.GetInput().MouseButton(4) && !world.GetInput().MousePressed(4) && !world.GetInput().MouseReleased(4));
                FInputSnapshot ordered; ordered.cursor={350,10}; ordered.edges={{false,GLFW_KEY_A,true,0,{80,80}},{true,0,true,0,{350,10}},{false,GLFW_KEY_A,false,0,{350,10}}}; deliver(ordered);
                assert(world.GetInput().KeyPressed(GLFW_KEY_A) && !world.GetInput().KeyReleased(GLFW_KEY_A));

                editor.viewportStatsMin_={220,42}; editor.viewportStatsMax_={290,78};
                FInputSnapshot escape; escape.cursor={250,60};
                escape.edges={{false,GLFW_KEY_ESCAPE,true,0,escape.cursor}};
                deliver(escape);
                assert(world.GetInput().KeyPressed(GLFW_KEY_ESCAPE) && !editor.pieEscapeStops_);

                escape.edges.insert(escape.edges.begin(), {false,GLFW_KEY_TAB,true,0,escape.cursor});
                FInputStateTestAccess::SetKey(escape.world, GLFW_KEY_TAB, true);
                deliver(escape);
                assert(!world.GetInput().KeyPressed(GLFW_KEY_TAB) && !world.GetInput().Key(GLFW_KEY_TAB));
                assert(world.GetInput().KeyPressed(GLFW_KEY_ESCAPE) && !editor.pieEscapeStops_);

                escape.cursor={350,60};
                escape.edges={{true,0,true,0,escape.cursor},{false,GLFW_KEY_ESCAPE,true,0,escape.cursor}};
                deliver(escape);
                assert(!world.GetInput().KeyPressed(GLFW_KEY_ESCAPE) && editor.pieEscapeStops_);

                ImGui::FocusWindow(ImGui::FindWindowByName("Editor panel"));
                escape.cursor={80,80};
                escape.edges={{true,0,true,0,escape.cursor},{false,GLFW_KEY_ESCAPE,true,0,escape.cursor}};
                deliver(escape);
                assert(world.GetInput().KeyPressed(GLFW_KEY_ESCAPE) && !editor.pieEscapeStops_);
                editor.playing_=false;
            }
            ImGui::EndFrame(); ImGui::DestroyContext();
        }
        {
            namespace fs = std::filesystem;
            const auto root=fs::temp_directory_path()/("editor-delete-route-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(root); std::ofstream(root/"asset.lua") << "return {}";
            ImGui::CreateContext(); auto& io=ImGui::GetIO(); io.IniFilename=nullptr; io.DisplaySize={800,600}; io.DeltaTime=1.f/60.f;
            unsigned char* pixels=nullptr; int w=0,h=0; io.Fonts->GetTexDataAsRGBA32(&pixels,&w,&h);
            {
                EditorEngine editor; editor.editorWorld_=new UWorld(); editor.contentDir_=root.u8string();
                ImGui::NewFrame(); ImGui::Begin("Content test"); editor.DrawContentBrowser(); ImGui::End(); ImGui::EndFrame();
                ImGuiWindow* child=nullptr;
                for (ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) if (std::string(window->Name).find("##assetBrowser")!=std::string::npos) child=window;
                assert(child); ImGui::FocusWindow(child); editor.cbSelected_="asset.lua";
                io.AddKeyEvent(ImGuiKey_Delete,true); ImGui::NewFrame(); ImGui::Begin("Content test"); editor.DrawContentBrowser();
                assert(editor.cbPendingDelete_=="asset.lua" && ImGui::IsPopupOpen("Delete?"));
                ImGui::End(); ImGui::EndFrame();
            }
            ImGui::DestroyContext(); fs::remove(root/"asset.lua"); fs::remove(root);
        }
        {
            UWorld world; auto* root=new AActor(); root->name="Duplicate"; world.Spawn(root);
            auto* duplicate=new AActor(); duplicate->name="Duplicate"; world.Spawn(duplicate);
            for(int i=0;i<1200;++i) { auto* child=new AActor(); child->name="child"+std::to_string(i); world.Spawn(child); child->RootComponent->AttachTo(root->RootComponent); }
            std::unique_ptr<UWorld> copy(FWorldSerializer::Load(FWorldSerializer::Save(world)));
            assert(copy && copy->GetScene().Actors.size()==1202);
            for(size_t i=2;i<copy->GetScene().Actors.size();++i) assert(copy->GetScene().Actors[i]->RootComponent->attachParent==copy->GetScene().Actors[0]->RootComponent);
        }
        {
            EditorEngine editor; editor.editorWorld_=new UWorld(); const auto initial=FWorldSerializer::Save(*editor.editorWorld_);
            auto* actor=new AActor(); auto& script=actor->AddComponent<UScriptComponent>(); editor.editorWorld_->Spawn(actor);
            for(int i=0;i<256;++i) script.EditProperties()["key"+std::to_string(i)]=double(i);
            editor.undoStack_.push_back(initial); editor.undoRevisions_.push_back(1); editor.revision_=2;
            assert(!editor.SetScriptOverride(script,"extra",1.0) && script.Properties().size()==256 && editor.undoStack_.size()==1);
            assert(!editor.SetScriptOverride(script,"key0",std::string(600000,'x')) && script.Properties().size()==256);
            script.EditProperties()["broken"]=1.0; assert(editor.RemoveScriptOverride(script,"broken") && script.Properties().size()==256);
            editor.Undo(); assert(editor.editorWorld_->GetScene().Actors.empty() && editor.undoStack_.empty());
        }
        {
            EditorEngine editor; editor.editorWorld_=new UWorld();
            const auto empty=FWorldSerializer::Save(*editor.editorWorld_);
            editor.undoStack_.push_back(empty); editor.undoRevisions_.push_back(10);
            editor.redoStack_.push_back(empty); editor.redoRevisions_.push_back(20);
            editor.revision_=30; editor.nextRevision_=31;
            editor.editorWorld_->Spawn(new AThrowingActor()); auto* original=editor.editorWorld_;
            assert(!editor.AddActor("Actor","blocked"));
            assert(editor.editorWorld_==original && editor.editorWorld_->GetScene().Actors.size()==1 && editor.revision_==30 && editor.nextRevision_==31);
            editor.Undo(); editor.Redo(); editor.BeginPIE();
            assert(editor.editorWorld_==original && !editor.playing_ && editor.undoStack_.size()==1 && editor.redoStack_.size()==1 && editor.undoRevisions_.back()==10 && editor.redoRevisions_.back()==20 && editor.revision_==30);
            assert(editor.cbStatus_.find("Play failed")!=std::string::npos && editor.showBuildLog_);
        }
        {
            struct FNonStandardSaveFailure : UActorComponent {
                std::string_view TypeName() const override { return "NonStandardSaveFailure"; }
                void Serialize(FArchive&) override { throw 42; }
            };
            namespace fs = std::filesystem;
            const auto dir = fs::temp_directory_path() / ("editor-save-exception-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            assert(fs::create_directory(dir));
            const auto current = dir / "Current.world";
            std::ofstream(current, std::ios::binary) << "previous save";
            EditorEngine editor;
            editor.editorWorld_ = new UWorld();
            editor.contentDir_ = dir.u8string();
            editor.worldName_ = "Current";
            editor.hasWorldPath_ = true;
            editor.savedRevision_ = 2;
            editor.revision_ = 3;
            auto* original = editor.editorWorld_;
            auto* actor = new AActor();
            actor->AddComponent<FNonStandardSaveFailure>();
            original->Spawn(actor);
            const auto pending = dir / "Next.world";
            editor.RequestWorldAction(EditorEngine::EWorldRequest::Open, pending);
            assert(!editor.SaveWorld());
            assert(!editor.WriteWorldTo("SaveAs") && !fs::exists(dir / "SaveAs.world"));
            assert(editor.pendingWorldRequest_ == EditorEngine::EWorldRequest::Open && editor.pendingWorldPath_ == pending);
            assert(editor.editorWorld_ == original && original->GetScene().Actors.front() == actor);
            assert(editor.hasWorldPath_ && editor.worldName_ == "Current" && editor.savedRevision_ == 2 && editor.revision_ == 3);
            assert(editor.cbStatus_.find("Could not save world") != std::string::npos);
            std::ifstream saved(current, std::ios::binary);
            assert(std::string(std::istreambuf_iterator<char>(saved), {}) == "previous save");
            saved.close();
            assert(fs::remove(current) && fs::remove(dir));
        }
        {
            struct ShutdownWidget : UWidget {
                AActor* actor = nullptr; bool* observed = nullptr;
                bool IsFocusable() const override { return true; }
                void OnFocusChanged(bool focused) override { if (!focused) *observed = actor->name == "Still alive"; }
            };
            bool observed = false;
            auto editor = std::make_unique<EditorEngine>();
            editor->editorWorld_ = new UWorld();
            auto* actor = new AActor(); actor->name = "Still alive"; editor->editorWorld_->Spawn(actor);
            auto widget = std::make_shared<ShutdownWidget>(); widget->actor = actor; widget->observed = &observed;
            editor->WidgetApp().AddToViewport(widget); editor->WidgetApp().SetFocus(widget.get());
            editor.reset(); assert(observed);
        }
        {
            struct BoundWidget : UWidget {
                AActor* actor = nullptr; int* ticks = nullptr; bool* destroyedAlive = nullptr;
                ~BoundWidget() override { *destroyedAlive = actor->name == "Old world"; }
                void Tick(float) override { ++*ticks; assert(actor->name == "Old world"); }
            };
            EditorEngine editor; editor.editorWorld_=new UWorld();
            auto* actor=new AActor(); actor->name="Old world"; editor.editorWorld_->Spawn(actor);
            int ticks=0; bool destroyedAlive=false;
            auto root=std::make_shared<BoundWidget>(); root->actor=actor; root->ticks=&ticks; root->destroyedAlive=&destroyedAlive;
            editor.WidgetApp().AddToViewport(root); root.reset();
            editor.SetEditorWorld(new UWorld(), "Replacement");
            editor.WidgetApp().Tick(); assert(destroyedAlive && ticks==0);
        }
        int owner = 0;
        FComponentFactory::Register("ProxyThrowComponent", []() -> UActorComponent* { return new FProxyThrowComponent; }, &owner);
        {
            EditorEngine editor; editor.editorWorld_=new UWorld(); auto* actor=new AActor();
            actor->AddComponent<FProxyThrowComponent>(); editor.editorWorld_->Spawn(actor);
            editor.AttachRenderScene(editor.editorWorld_);
            auto* original=editor.editorWorld_; auto* scene=original->GetRenderScene();
            const auto snapshot=FWorldSerializer::Save(*original);
            editor.undoStack_={snapshot}; editor.undoRevisions_={10};
            editor.redoStack_={snapshot}; editor.redoRevisions_={20}; editor.revision_=30;
            FProxyThrowComponent::fail=true;
            editor.Undo(); editor.Redo(); editor.BeginPIE();
            assert(editor.editorWorld_==original && original->GetRenderScene()==scene && !editor.playing_);
            assert(editor.undoStack_.size()==1 && editor.redoStack_.size()==1 && editor.revision_==30);
            const auto path=std::filesystem::temp_directory_path()/"goldfish-r5-open-proxy.world";
            assert(FWorldSerializer::SaveToFile(*original,path.string().c_str()));
            editor.LoadWorld(path.string());
            assert(editor.editorWorld_==original && original->GetRenderScene()==scene && editor.undoStack_.size()==1 && editor.redoStack_.size()==1 && editor.revision_==30);
            assert(editor.cbStatus_.find("Open world failed")!=std::string::npos); std::filesystem::remove(path);
            FProxyThrowComponent::fail=false;
        }
        {
            EditorEngine editor; editor.editorWorld_=new UWorld(); auto* actor=new AActor(); actor->name="Landscape";
            auto* landscape=new ULandscapeComponent(); landscape->Resize(4,4); actor->SetMesh(landscape);
            actor->AddComponent<FProxyThrowComponent>(); editor.editorWorld_->Spawn(actor); landscape->SetHeight(0,0,5.f);
            const auto snapshot=FWorldSerializer::Save(*editor.editorWorld_);
            editor.undoStack_={snapshot,snapshot}; editor.undoRevisions_={10,11}; editor.revision_=12;
            editor.landscapeDrag_=landscape; editor.landscapeDragUndo_=true; editor.landscapeDragUndoRevision_=10;
            editor.landscapeDragActorIndex_=0; editor.landscapeDragActorName_="Landscape";
            for(size_t i=0;i<actor->Components().size();++i) if(actor->Components()[i].get()==landscape) editor.landscapeDragComponentIndex_=i;
            editor.landscapeDragX_=0; editor.landscapeDragZ_=0; editor.landscapeDragStartHeight_=0;
            FProxyThrowComponent::fail=true; editor.EndLandscapeDrag(true); FProxyThrowComponent::fail=false;
            assert(landscape->Heights[0]==5.f && editor.undoStack_.size()==2 && editor.undoStack_[1]==snapshot && editor.revision_==12 && editor.landscapeDrag_==landscape);
            editor.EndLandscapeDrag(false);
        }
        FComponentFactory::Register("LoadThrowComponent", []() -> UActorComponent* { return new FLoadThrowComponent; }, &owner);
        {
            EditorEngine editor; editor.editorWorld_=new UWorld(); auto* actor=new AActor();
            actor->AddComponent<FLoadThrowComponent>(); editor.editorWorld_->Spawn(actor);
            const auto snapshot=FWorldSerializer::Save(*editor.editorWorld_);
            editor.undoStack_.push_back(snapshot); editor.undoRevisions_.push_back(10);
            editor.redoStack_.push_back(snapshot); editor.redoRevisions_.push_back(20); editor.revision_=30;
            auto* original=editor.editorWorld_;
            editor.Undo(); editor.Redo(); editor.BeginPIE();
            assert(editor.editorWorld_==original && editor.editorWorld_->GetScene().Actors[0]==actor && !editor.playing_);
            assert(editor.undoStack_.size()==1 && editor.redoStack_.size()==1 && editor.undoRevisions_.back()==10 && editor.redoRevisions_.back()==20 && editor.revision_==30);
            assert(editor.cbStatus_.find("load-only failure")!=std::string::npos);
        }
        {
            EditorEngine editor; editor.editorWorld_=new UWorld(); auto* actor=new AActor(); actor->name="Landscape";
            auto* landscape=new ULandscapeComponent(); landscape->Resize(4,4); actor->SetMesh(landscape);
            actor->AddComponent<FLoadThrowComponent>(); editor.editorWorld_->Spawn(actor); landscape->SetHeight(0,0,5.f);
            const auto snapshot=FWorldSerializer::Save(*editor.editorWorld_);
            editor.undoStack_={snapshot,snapshot}; editor.undoRevisions_={10,11}; editor.revision_=12;
            editor.landscapeDrag_=landscape; editor.landscapeDragUndo_=true; editor.landscapeDragUndoRevision_=10;
            editor.landscapeDragActorIndex_=0; editor.landscapeDragActorName_="Landscape";
            for(size_t i=0;i<actor->Components().size();++i) if(actor->Components()[i].get()==landscape) editor.landscapeDragComponentIndex_=i;
            editor.landscapeDragX_=0; editor.landscapeDragZ_=0; editor.landscapeDragStartHeight_=0;
            editor.EndLandscapeDrag(true);
            assert(landscape->Heights[0]==5.f && editor.undoStack_.size()==2 && editor.undoStack_[1]==snapshot && editor.revision_==12 && editor.landscapeDrag_==landscape);
            editor.EndLandscapeDrag(false);
        }
        FActorFactory::Register("ThrowingActor", []() -> AActor* { return new AThrowingActor; }, &owner);
        const auto beforeWorlds = UWorld::LiveWorldCount();
        try { std::unique_ptr<UWorld> rejected(FWorldSerializer::Load("WorldFormat = 3\n[Actor]\nType = ThrowingActor\n")); assert(false); }
        catch (const std::runtime_error&) {}
        assert(AThrowingActor::live == 0 && UWorld::LiveWorldCount() == beforeWorlds);
        FComponentFactory::Register("ThrowingComponent", []() -> UActorComponent* { return new FThrowingComponent; }, &owner);
        const std::string componentText = "WorldFormat = 3\n[Actor]\nType = Actor\n[Component]\nType = ThrowingComponent\n";
        try { std::unique_ptr<UWorld> rejected(FWorldSerializer::LoadForReload(componentText)); assert(false); }
        catch (const std::runtime_error&) {}
        assert(FThrowingComponent::live == 0 && UWorld::LiveWorldCount() == beforeWorlds);
        {
            const std::string text = "WorldFormat = 3\n[Actor]\nType = ThrowingActor\nName = Unsaved\nCustom = retained\n[Component]\nType = ThrowingComponent\nOther = retained\n";
            std::unique_ptr<UWorld> recovery(FWorldSerializer::LoadWithoutModule(text, &owner));
            assert(recovery && recovery->GetScene().Actors.size() == 1);
            const auto saved = FWorldSerializer::Save(*recovery);
            assert(saved.find("Type = ThrowingActor") != std::string::npos && saved.find("Custom = retained") != std::string::npos);
            assert(saved.find("Type = ThrowingComponent") != std::string::npos && saved.find("Other = retained") != std::string::npos);
        }
        assert(AThrowingActor::live == 0 && FThrowingComponent::live == 0 && UWorld::LiveWorldCount() == beforeWorlds);
        { std::unique_ptr<UWorld> normal(FWorldSerializer::Load(componentText)); assert(normal); }
        assert(FThrowingComponent::live == 0 && UWorld::LiveWorldCount() == beforeWorlds);
        FActorFactory::Register("ConstructedMesh", []() -> AActor* { return new AConstructedMesh; }, &owner);
        FActorFactory::Register("MixedSubobjects", []() -> AActor* { return new AMixedSubobjects; }, &owner);
        {
            auto world = std::make_unique<UWorld>();
            auto* mixed = new AMixedSubobjects(); world->Spawn(mixed);
            for (int i=0; i<3; ++i) {
                world.reset(FWorldSerializer::LoadForReload(FWorldSerializer::Save(*world)));
                auto* copy = dynamic_cast<AMixedSubobjects*>(world->GetScene().Actors[0]);
                assert(copy && copy->Components().size() == 3 && copy->mesh == copy->builtin);
            }
        }
        {
            UWorld world; auto* actor=new AMixedSubobjects(); world.Spawn(actor);
            actor->RootComponent->SetRelativeTransform({30,0,0},{0,0,0},{1,1,1});
            actor->named->Detach(); actor->named->SetRelativeTransform({4,5,6},{0,0,0},{1,1,1});
            auto text=FWorldSerializer::Save(world);
            std::unique_ptr<UWorld> copy(FWorldSerializer::LoadForReload(text));
            auto* restored=dynamic_cast<AMixedSubobjects*>(copy->GetScene().Actors[0]);
            assert(restored && !restored->named->attachParent && restored->named->GetWorldLocation()==glm::vec3(4,5,6));
        }
        {
            UWorld world;
            auto* actor = new AMixedSubobjects(); world.Spawn(actor);
            actor->SetRootComponent(actor->named, true);
            actor->builtin->SetRelativeTransform({1.f, 2.f, 3.f}, {10.f, 20.f, 30.f}, {2.f, 3.f, 4.f});
            std::unique_ptr<UWorld> copy(FWorldSerializer::LoadForReload(FWorldSerializer::Save(world)));
            auto* result = dynamic_cast<AMixedSubobjects*>(copy->GetScene().Actors[0]);
            assert(result && result->RootComponent == result->named && result->Components().size() == 3);
            assert(result->builtin->relLocation == glm::vec3(1.f, 2.f, 3.f));
            assert(result->builtin->relRotation == glm::vec3(10.f, 20.f, 30.f));
            assert(result->builtin->relScale == glm::vec3(2.f, 3.f, 4.f));
            assert(result->named->attachParent == nullptr);
            assert(result->Components()[0].get() != result->Components()[2].get());
            result->named->AttachTo(result->named);
            assert(result->named->attachParent == nullptr);
            result->named->AttachTo(result->builtin);
            assert(result->named->attachParent == nullptr);
        }
        {
            const std::string invalid = "WorldFormat = 3\n[Actor]\nType = Actor\n"
                "[Component]\nType = Scene\nRoot = 1\nParentComponent = 1\n"
                "[Component]\nType = Scene\nParentComponent = 0\n";
            std::unique_ptr<UWorld> copy(FWorldSerializer::Load(invalid));
            assert(copy && copy->GetScene().Actors.size() == 1);
            auto* actor = copy->GetScene().Actors[0];
            assert(actor->Components().size() == 2);
            auto* child = dynamic_cast<USceneComponent*>(actor->Components()[1].get());
            assert(child && child->attachParent != actor->RootComponent);
        }
        {
            auto world = std::make_unique<UWorld>();
            world->Spawn(new AConstructedMesh());
            for (int i=0; i<5; ++i) {
                auto text = FWorldSerializer::Save(*world);
                world.reset(FWorldSerializer::LoadForReload(text));
                auto* actor = dynamic_cast<AConstructedMesh*>(world->GetScene().Actors[0]);
                assert(actor && actor->Components().size() == 2 && actor->builtin == actor->mesh);
            }
        }
        RegisterClassInfo(ATestSpinner::StaticClassInfo(), &owner);
        FActorFactory::Register("TestSpinner", []() -> AActor* { return new ATestSpinner; }, &owner);
        {
            UWorld world; auto* actor=new ATestSpinner(); actor->Label="  first\n[Actor]\nlast \t"; world.Spawn(actor);
            auto text=FWorldSerializer::Save(world);
            std::unique_ptr<UWorld> copy(FWorldSerializer::Load(text));
            auto* result=dynamic_cast<ATestSpinner*>(copy->GetScene().Actors[0]);
            assert(result && result->Label==actor->Label && copy->GetScene().Actors.size()==1);
            const std::string markerLine="__ReflectedStringV1_4c6162656c = 1\n";
            const auto marker=text.find(markerLine); assert(marker!=std::string::npos);
            text.erase(marker,markerLine.size());
            const auto label=text.find("Label = "); assert(label!=std::string::npos);
            text.replace(label,text.find('\n',label)-label,"Label = @str1:beef");
            std::unique_ptr<UWorld> legacy(FWorldSerializer::Load(text));
            assert(dynamic_cast<ATestSpinner*>(legacy->GetScene().Actors[0])->Label=="@str1:beef");
        }
        {
            EditorEngine guarded;
            guarded.RecordReloadAttempt(10, 100);
            assert(guarded.HasObservedDll(10, 100)); // rejected candidate is not retried
            assert(!guarded.HasObservedDll(11, 100) && !guarded.HasObservedDll(10, 101));
            guarded.RecordReloadAttempt(11, 100); // accepted copy, independent of the current source
            assert(!guarded.HasObservedDll(12, 110)); // a second build remains visible
            guarded.gizmoWasUsing_ = true; guarded.UpdateGizmoLatch(false, true);
            assert(!guarded.gizmoWasUsing_);
            guarded.gizmoWasUsing_ = true; guarded.UpdateGizmoLatch(true, false);
            assert(!guarded.gizmoWasUsing_);
            guarded.gizmoWasUsing_ = true; guarded.UpdateGizmoLatch(true, true);
            assert(guarded.gizmoWasUsing_); guarded.gizmoWasUsing_ = false;
            guarded.editorWorld_ = new UWorld();
            guarded.pieWorld_ = new UWorld();
            guarded.playing_ = true;
            guarded.reloadDeferred_ = true;
            UWorld* original = guarded.editorWorld_;
            guarded.LoadWorld("missing-world.world");
            guarded.Undo(); guarded.Redo(); assert(!guarded.NewWorld(std::make_unique<UWorld>(), "Guarded"));
            assert(guarded.editorWorld_ == original && guarded.playing_);
            guarded.OnStop();
            assert(!guarded.playing_ && guarded.reloadDeferred_ && guarded.editorWorld_ == original);
            guarded.reloadDeferred_ = false;
        }
        EditorEngine editor;
        editor.editorWorld_ = new UWorld();
        auto* parent = new ATestSpinner(); parent->name = "Parent";
        auto* mesh = new UMeshComponent(); mesh->meshRef = "/Engine/BasicShapes/Cube.mesh";
        mesh->mesh = UMesh::Resolve(mesh->meshRef);
        assert(mesh->mesh);
        parent->SetMesh(mesh);
        parent->unknownProps.push_back({"Zulu", "Zulu = 77"});
        auto* unknown = new FUnknownComponent(); unknown->unknownProps.push_back({"Ghost", "Ghost = 99"}); parent->AdoptComponent(unknown);
        auto* script = new UScriptComponent(); script->SetScriptPath("Content/Scripts/Boot.lua"); script->SetEnabled(false); parent->AdoptComponent(script);
        editor.editorWorld_->Spawn(parent);
        auto* child = new AActor(); child->name = "Child";
        auto* secondMesh = new UMeshComponent(); secondMesh->meshRef = mesh->meshRef; secondMesh->mesh = mesh->mesh;
        child->SetMesh(secondMesh); editor.editorWorld_->Spawn(child);
        child->RootComponent->AttachTo(parent->RootComponent);
        std::unique_ptr<UWorld> copy(editor.CopyWorld(*editor.editorWorld_, true));
        const auto& actors = copy->GetScene().Actors;
        assert(actors.size() == 2 && dynamic_cast<ATestSpinner*>(actors[0]));
        assert(static_cast<ATestSpinner*>(actors[0])->Speed == 3.5f);
        std::unique_ptr<AActor> reflectedClone(editor.CloneActor(parent));
        assert(dynamic_cast<ATestSpinner*>(reflectedClone.get())->Speed == 3.5f);
        assert(actors[1]->RootComponent->attachParent == actors[0]->RootComponent);
        assert(actors[0]->mesh->mesh == mesh->mesh && actors[1]->mesh->mesh == mesh->mesh);
        assert(actors[0]->Components().size() == parent->Components().size());
        auto* copiedScript = actors[0]->FindComponent<UScriptComponent>();
        assert(copiedScript && copiedScript->ScriptPath() == script->ScriptPath() && !copiedScript->IsEnabled());
        auto copiedText=FWorldSerializer::Save(*copy); assert(copiedText.find("Zulu = 77")!=std::string::npos && copiedText.find("Type = UnknownBeforeLandscapes")!=std::string::npos && copiedText.find("Ghost = 99")!=std::string::npos);
        {
            UWorld source;
            auto* actor = new AActor(); actor->name = "Landscapes";
            actor->AdoptComponent(new FUnknownComponent());
            auto* a = new ULandscapeComponent(); a->Resize(4,4);
            auto* b = new ULandscapeComponent(); b->Resize(4,4); b->SetHeight(1,1,1.f);
            actor->AdoptComponent(a); actor->AdoptComponent(b); source.Spawn(actor);
            UMesh* aMesh = a->mesh; UMesh* bMesh = b->mesh;
            std::unique_ptr<UWorld> pie(editor.CopyWorld(source, true));
            assert(a->mesh == aMesh && b->mesh == bMesh && a->mesh && b->mesh);
            assert(a->Heights[5] == 0.f && b->Heights[5] == 1.f);
            const auto& parts = pie->GetScene().Actors[0]->Components();
            assert(parts.size() == 4);
            auto* ca = dynamic_cast<ULandscapeComponent*>(parts[2].get());
            auto* cb = dynamic_cast<ULandscapeComponent*>(parts[3].get());
            assert(ca && cb && ca->mesh && cb->mesh && ca->Heights[5] == 0.f && cb->Heights[5] == 1.f);
            std::unique_ptr<AActor> clone(editor.CloneActor(actor, true));
            assert(clone && a->mesh == aMesh && b->mesh == bMesh);
        }
        editor.selected_ = 1;
        editor.PushUndo(); child->SetActorLocation({5.f, 0.f, 0.f}); editor.Undo();
        auto undoText=FWorldSerializer::Save(*editor.editorWorld_); assert(undoText.find("Zulu = 77")!=std::string::npos && undoText.find("Type = UnknownBeforeLandscapes")!=std::string::npos && undoText.find("Ghost = 99")!=std::string::npos);
        assert(editor.selected_ == 1);
        assert(editor.editorWorld_->GetScene().Actors[1]->GetActorLocation().x == 0.f);
        copy.reset();
        auto& existing = editor.editorWorld_->GetScene().Actors;
        existing[0]->name = existing[1]->name = "Duplicate";
        editor.selected_ = 1; editor.detailsLocked_ = true; editor.detailsLockedActor_ = existing[1];
        FEditorOutliner::RestoreHidden(editor.editorWorld_, {"Duplicate"}, {1});
        editor.PushUndo(); existing[1]->SetActorLocation({3.f, 0.f, 0.f}); editor.Undo();
        auto& restored = editor.editorWorld_->GetScene().Actors;
        assert(editor.selected_ == 1 && editor.detailsLockedActor_ == restored[1]);
        assert(!FEditorOutliner::IsActorHidden(restored[0]) && FEditorOutliner::IsActorHidden(restored[1]));
        for (int i = 0; i < 10; ++i) editor.PushUndo();
        assert(UWorld::LiveWorldCount() == 1);
        assert(dynamic_cast<ATestSpinner*>(editor.editorWorld_->GetScene().Actors[0])->Speed == 3.5f);
        editor.selected_=0; editor.CopySelected(); editor.PasteClipboard();
        assert(dynamic_cast<ATestSpinner*>(editor.editorWorld_->GetScene().Actors.back())->Speed == 3.5f);
        auto pasteText=FWorldSerializer::Save(*editor.editorWorld_); auto lastActor=pasteText.rfind("[Actor]\n"); assert(lastActor!=std::string::npos && pasteText.find("Zulu = 77",lastActor)!=std::string::npos && pasteText.find("Type = UnknownBeforeLandscapes",lastActor)!=std::string::npos && pasteText.find("Ghost = 99",lastActor)!=std::string::npos);
        FComponentFactory::UnregisterModule(&owner);
        FActorFactory::UnregisterModule(&owner);
        UnregisterClassInfoModule(&owner);
    }
};
static void TestNamedSubobjectChanges() {
    int owner = 0;
    FActorFactory::Register("NativeLayout", []() -> AActor* { return new ANativeLayoutA; }, &owner);
    std::string text;
    {
        UWorld world; auto* actor = new ANativeLayoutA();
        actor->head->MaxDrawDistance = 11.f; actor->body->MaxDrawDistance = 22.f; actor->removed->MaxDrawDistance = 33.f;
        auto* userMesh = new UMeshComponent(); userMesh->MaxDrawDistance = 55.f; actor->AdoptComponent(userMesh);
        world.Spawn(actor); text = FWorldSerializer::Save(world);
        assert(text.find("Subobject = Head") != std::string::npos);
    }
    FActorFactory::UnregisterModule(&owner);
    FActorFactory::Register("NativeLayout", []() -> AActor* { return new ANativeLayoutChanged; }, &owner);
    {
        std::unique_ptr<UWorld> world(FWorldSerializer::LoadForReload(text));
        auto* actor = dynamic_cast<ANativeLayoutChanged*>(world->GetScene().Actors[0]);
        assert(actor && actor->body && actor->physics == actor->body);
        bool preserved = false;
        for (const auto& c : actor->Components())
            if (c->unknownTypePlaceholder && c->defaultSubobjectName == "Body" && c->TypeName() == "Mesh") preserved = true;
        assert(preserved && FWorldSerializer::Save(*world).find("MaxDrawDistance = 22") != std::string::npos);
    }
    FActorFactory::UnregisterModule(&owner);
    FActorFactory::Register("NativeLayout", []() -> AActor* { return new ANativeLayoutB; }, &owner);
    {
        std::unique_ptr<UWorld> world(FWorldSerializer::LoadForReload(text));
        auto* actor = dynamic_cast<ANativeLayoutB*>(world->GetScene().Actors[0]);
        assert(actor && actor->mesh == actor->body && actor->head->MaxDrawDistance == 11.f && actor->body->MaxDrawDistance == 22.f);
        assert(actor->added->MaxDrawDistance == 44.f && actor->Components().size() == 6);
        bool orphan = false, user = false;
        for (const auto& c : actor->Components()) {
            if (c->unknownTypePlaceholder && c->defaultSubobjectName == "Removed") orphan = true;
            if (auto* m = dynamic_cast<UMeshComponent*>(c.get())) if (m->defaultSubobjectName.empty() && m->MaxDrawDistance == 55.f) user = true;
        }
        assert(orphan && user);
        text = FWorldSerializer::Save(*world);
        assert(text.find("Subobject = Removed") != std::string::npos);
    }
    FActorFactory::UnregisterModule(&owner);
    FActorFactory::Register("NativeLayout", []() -> AActor* { return new ANativeLayoutA; }, &owner);
    {
        std::unique_ptr<UWorld> world(FWorldSerializer::LoadForReload(text));
        auto* actor = dynamic_cast<ANativeLayoutA*>(world->GetScene().Actors[0]);
        assert(actor && actor->mesh == actor->body && actor->head->MaxDrawDistance == 11.f && actor->body->MaxDrawDistance == 22.f);
        assert(actor->removed->MaxDrawDistance == 33.f && actor->Components().size() == 6);
        bool user = false;
        for (const auto& c : actor->Components()) if (auto* m = dynamic_cast<UMeshComponent*>(c.get())) if (m->defaultSubobjectName.empty() && m->MaxDrawDistance == 55.f) user = true;
        assert(user);
        assert(FWorldSerializer::Save(*world).find("Subobject = Added") != std::string::npos);
    }
    FActorFactory::UnregisterModule(&owner);
}
int main() { _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT); _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE); _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR); FEditorDeletionTestAccess::Run(); TestNamedSubobjectChanges(); }
