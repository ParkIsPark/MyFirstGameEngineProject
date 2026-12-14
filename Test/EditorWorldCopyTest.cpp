#include "EditorEngine.h"
#include "FArchive.h"
#include "../Engine/Core/Reflection/ReflectMacros.h"
#include "FWorldSerializer.h"
#include "AActor.h"
#include "UScene.h"
#include "UMeshComponent.h"
#include "UScriptComponent.h"
#include "ULandscapeComponent.h"
#include "UI/FEditorPanels.h"
#include <cassert>
#include <memory>

class ATestSpinner : public AActor {
public:
    float Speed = 3.5f;
    static FClassInfo* StaticClassInfo();
    const char* TypeName() const override { return "TestSpinner"; }
};
REFLECT_BEGIN(ATestSpinner, AActor, "TestSpinner") PROP(Speed, PF_Editable|PF_Saved) REFLECT_END()
class FUnknownComponent : public UActorComponent {
public:
    std::string_view TypeName() const override { return "UnknownBeforeLandscapes"; }
};
struct FEditorDeletionTestAccess {
    static void Run() {
        int owner = 0;
        RegisterClassInfo(ATestSpinner::StaticClassInfo(), &owner);
        FActorFactory::Register("TestSpinner", []() -> AActor* { return new ATestSpinner; }, &owner);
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
            auto* aMesh = a->mesh; auto* bMesh = b->mesh;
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
        FActorFactory::UnregisterModule(&owner);
        UnregisterClassInfoModule(&owner);
    }
};
int main() { FEditorDeletionTestAccess::Run(); }
