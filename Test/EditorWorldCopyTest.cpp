#include "EditorEngine.h"
#include "FArchive.h"
#include "FWorldSerializer.h"
#include "AActor.h"
#include "UScene.h"
#include "UMeshComponent.h"
#include "UScriptComponent.h"
#include "UI/FEditorPanels.h"
#include <cassert>
#include <memory>

class ATestSpinner : public AActor {
public:
    const char* TypeName() const override { return "TestSpinner"; }
};
struct FEditorDeletionTestAccess {
    static void Run() {
        int owner = 0;
        FActorFactory::Register("TestSpinner", []() -> AActor* { return new ATestSpinner; }, &owner);
        EditorEngine editor;
        editor.editorWorld_ = new UWorld();
        auto* parent = new ATestSpinner(); parent->name = "Parent";
        auto* mesh = new UMeshComponent(); mesh->meshRef = "/Engine/BasicShapes/Cube.mesh";
        mesh->mesh = UMesh::Resolve(mesh->meshRef);
        assert(mesh->mesh);
        parent->SetMesh(mesh);
        auto* script = new UScriptComponent(); script->SetScriptPath("Content/Scripts/Boot.lua"); script->SetEnabled(false); parent->AdoptComponent(script);
        editor.editorWorld_->Spawn(parent);
        auto* child = new AActor(); child->name = "Child";
        auto* secondMesh = new UMeshComponent(); secondMesh->meshRef = mesh->meshRef; secondMesh->mesh = mesh->mesh;
        child->SetMesh(secondMesh); editor.editorWorld_->Spawn(child);
        child->RootComponent->AttachTo(parent->RootComponent);
        std::unique_ptr<UWorld> copy(editor.CopyWorld(*editor.editorWorld_, true));
        const auto& actors = copy->GetScene().Actors;
        assert(actors.size() == 2 && dynamic_cast<ATestSpinner*>(actors[0]));
        assert(actors[1]->RootComponent->attachParent == actors[0]->RootComponent);
        assert(actors[0]->mesh->mesh == mesh->mesh && actors[1]->mesh->mesh == mesh->mesh);
        assert(actors[0]->Components().size() == parent->Components().size());
        auto* copiedScript = dynamic_cast<UScriptComponent*>(actors[0]->Components().back().get());
        assert(copiedScript && copiedScript->ScriptPath() == script->ScriptPath() && !copiedScript->IsEnabled());
        editor.selected_ = 1;
        editor.PushUndo(); child->SetActorLocation({5.f, 0.f, 0.f}); editor.Undo();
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
        FActorFactory::UnregisterModule(&owner);
    }
};
int main() { FEditorDeletionTestAccess::Run(); }
