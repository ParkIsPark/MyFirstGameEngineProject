// Current complete recipe: powershell -NoProfile -ExecutionPolicy Bypass -File Test/RunStandaloneTests.ps1 -Name ScriptEditorBootTest
// Prerequisite: Engine.sln Debug|Win32. Older direct compile examples follow.
// GL-free real Engine/Editor boot and clone boundary test. From repo root:
// $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
// $msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find MSBuild\**\Bin\MSBuild.exe | Select-Object -First 1
// & $msbuild Engine.sln /m /p:Configuration=Debug /p:Platform=Win32 /clp:ErrorsOnly
// $includes = (Get-ChildItem Engine -Directory -Recurse).FullName | ForEach-Object { '/I"' + $_ + '"' }
// $cmd = 'call "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" -arch=x86 >nul && cl /nologo /std:c++17 /EHsc /MDd /DWIN32 /D_DEBUG /Iinclude ' + ($includes -join ' ') + ' Test\ScriptEditorBootTest.cpp /Fe:script_editor_boot_test.exe bin\Engine.lib /link /LIBPATH:lib glew32.lib freeglut.lib glfw3dll.lib opengl32.lib glu32.lib assimp-vc143-mt.lib'; & cmd.exe /d /c $cmd
// $env:Path = "$PWD\bin;$env:Path"; .\script_editor_boot_test.exe
#include "Engine.h"
#include "EditorEngine.h"
#include "UScriptSubsystem.h"
#include "UScriptComponent.h"
#include "FWorldSerializer.h"
#include "FArchive.h"
#include "ALight.h"
#include "PointLightComponent.h"
#include "UMeshComponent.h"
#include "UBoxComponent.h"
#include "APostProcessVolume.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <chrono>
#include <sstream>
#include <cmath>
#include <stdexcept>
#ifdef NDEBUG
#error ScriptEditorBootTest requires assertions enabled
#endif

template<class T> struct BootAdapter : T {
    using T::BootWorld;
    UWorld* StartupWorld() { return this->World(); }
    void StartupName(const char* name) { this->proj_.startupWorld = name; }
    UScriptSubsystem* Scripts() { return this->subsystems_.template Get<UScriptSubsystem>(); }
};
struct EditorAdapter : BootAdapter<EditorEngine> {
    using EditorEngine::CloneActor;
    using EditorEngine::CopyWorld;
};

// Exercise the production deletion and snapshot path without an ImGui/GL boot.
struct FEditorDeletionTestAccess {
    template<class Check> static void CheckFailedGameSpawn(Check check) {
        int owner=0;
        FActorFactory::Register("NullGameActor", []() -> AActor* { return nullptr; }, &owner);
        FActorFactory::Register("ThrowGameActor", []() -> AActor* { throw std::runtime_error("constructor failed"); }, &owner);
        EditorEngine editor; editor.editorWorld_=new UWorld;
        editor.redoStack_.push_back("sentinel");
        check(!editor.AddActor("NullGameActor","null",true) && editor.undoStack_.empty() && editor.redoStack_.size()==1,
              "null game actor does not change undo or redo");
        check(!editor.AddActor("ThrowGameActor","throw",true) && editor.undoStack_.empty() && editor.redoStack_.size()==1 && editor.cbStatus_.find("constructor failed")!=std::string::npos,
              "throwing game actor reports status without changing undo or redo");
        FActorFactory::UnregisterModule(&owner);
    }
    template<class Check> static void CheckViewportPick(Check check) {
        EditorEngine editor; editor.editorWorld_=new UWorld;
        auto* actor=new AActor(); editor.editorWorld_->Spawn(actor);
        auto* other=new AActor(); editor.editorWorld_->Spawn(other); editor.selected_=0;
        auto hit=std::make_shared<FViewportPickRequest>(); hit->worldId=editor.editorWorld_->RenderHistoryId;
        hit->ok=true; hit->owner=reinterpret_cast<std::uintptr_t>(other); hit->ready.store(true);
        editor.viewportPick_=hit; editor.ApplyViewportPick();
        check(editor.selected_==1, "pick selects the matching actor");
        auto empty=std::make_shared<FViewportPickRequest>(); empty->worldId=editor.editorWorld_->RenderHistoryId;
        empty->ok=true; empty->ready.store(true); editor.viewportPick_=empty; editor.ApplyViewportPick();
        check(editor.selected_==-1, "background pick clears selection");
        auto stale=std::make_shared<FViewportPickRequest>(); stale->worldId=editor.editorWorld_->RenderHistoryId;
        stale->ok=true; stale->owner=0; stale->ready.store(true); editor.viewportPick_=stale;
        editor.SetEditorWorld(new UWorld,"New"); editor.selected_=7; editor.ApplyViewportPick();
        check(editor.selected_==7 && !editor.viewportPick_, "stale pick after world switch is ignored");
        auto queued=std::make_shared<FViewportPickRequest>();
        editor.worldRenderer_.QueuePick(queued);
        check(editor.worldRenderer_.CancelQueuedPick(queued) && !editor.worldRenderer_.CancelQueuedPick(queued),
              "a queued pick can be cancelled exactly once before switching renderer");
    }
    template<class Check> static void CheckRenderOverrideHistory(Check check) {
        EditorEngine editor; editor.editorWorld_=new UWorld;
        editor.editorWorld_->GetScene().renderOverrides.rayTracing=true;
        editor.PushUndo(); editor.editorWorld_->GetScene().renderOverrides.rayTracing=false;
        editor.Undo();
        check(editor.editorWorld_->GetScene().renderOverrides.rayTracing==true, "Undo restores world render override");
        editor.Redo();
        check(editor.editorWorld_->GetScene().renderOverrides.rayTracing==false, "Redo restores world render override");
    }
    template<class Check> static void CheckPostProcessHistory(Check check) {
        EditorEngine editor; editor.editorWorld_ = new UWorld;
        auto* volume = new APostProcessVolume(); volume->name = "Volume";
        volume->HalfExtents = {2.f, 3.f, 4.f}; volume->Priority = 7.f; volume->BlendRadius = 5.f;
        volume->Settings.bOverride_Saturation = true; volume->Settings.Saturation = .25f;
        volume->Settings.SetExposureBiasEV(4.f); volume->Settings.bOverride_ExposureBiasEV = false;
        volume->Settings.bOverride_Filters = true;
        volume->Settings.Filters.push_back({EPostProcessFilter::Grayscale, EPostProcessLocation::AfterTonemap, .7f, 0.f});
        editor.editorWorld_->Spawn(volume);
        auto* actor = new AActor(); actor->name = "Component";
        auto* box = new UBoxComponent(); actor->SetPhysics(box);
        auto& component = actor->AddComponent<UPostProcessComponent>(); component.AttachTo(box);
        component.Settings.bOverride_Contrast = true; component.Settings.Contrast = 1.5f;
        editor.editorWorld_->Spawn(actor); editor.RebuildActorNames();
        std::unique_ptr<UWorld> pie(editor.CopyWorld(*editor.editorWorld_, true));
        auto* pv = dynamic_cast<APostProcessVolume*>(pie->GetScene().Actors[0]);
        auto* pc = pie->GetScene().Actors[1]->FindComponent<UPostProcessComponent>();
        check(pv && pv->Settings.Saturation == .25f && pv->Settings.Filters.size() == 1 &&
              pv->HalfExtents == glm::vec3(2.f, 3.f, 4.f) && pv->Priority == 7.f && pv->BlendRadius == 5.f &&
              pc && pc->Settings.Contrast == 1.5f && pc->attachParent == pie->GetScene().Actors[1]->physics,
              "PIE copy preserves volume and component settings and attachment");
        const bool pieDormant = pv && !pv->Settings.bOverride_ExposureBiasEV && pv->Settings.GetExposureBiasEV() == 4.f;
        if (pv) { pv->bUnbound = true; pv->Settings.bOverride_ExposureBiasEV = true; }
        check(pieDormant && pie->ResolvePostProcessSettings({}, 0.f).GetExposureBiasEV() == 4.f,
              "PIE clone retains dormant exposure and applies it after re-enable");
        editor.PushUndo(); volume->Settings.Saturation = 0.f;
        volume->Settings.SetExposureBiasEV(9.f); volume->Settings.bOverride_ExposureBiasEV = false;
        editor.Undo();
        pv = dynamic_cast<APostProcessVolume*>(editor.editorWorld_->GetScene().Actors[0]);
        check(pv && pv->Settings.Saturation == .25f && pv->Settings.Filters.size() == 1,
              "Undo restores volume settings and filters");
        const bool undoDormant = pv && !pv->Settings.bOverride_ExposureBiasEV && pv->Settings.GetExposureBiasEV() == 4.f;
        if (pv) { pv->bUnbound = true; pv->Settings.bOverride_ExposureBiasEV = true; }
        check(undoDormant && editor.editorWorld_->ResolvePostProcessSettings({}, 0.f).GetExposureBiasEV() == 4.f,
              "Undo retains dormant exposure and applies it after re-enable");
        if (pv) { pv->bUnbound = false; pv->Settings.bOverride_ExposureBiasEV = false; }
        editor.Redo();
        pv = dynamic_cast<APostProcessVolume*>(editor.editorWorld_->GetScene().Actors[0]);
        check(pv && pv->Settings.Saturation == 0.f, "Redo restores volume edit");
        check(pv && !pv->Settings.bOverride_ExposureBiasEV && pv->Settings.GetExposureBiasEV() == 9.f,
              "Redo retains edited dormant exposure");
    }
    template<class Check> static void CheckVolumeTieOrder(Check check) {
        EditorEngine editor; editor.editorWorld_ = new UWorld;
        auto* first = new AActor(); first->name = "Cube"; editor.editorWorld_->Spawn(first);
        auto* second = new AActor(); second->name = "Cube"; editor.editorWorld_->Spawn(second);
        auto& laterActor = second->AddComponent<UPostProcessComponent>(); laterActor.bUnbound = true;
        laterActor.Settings.bOverride_Contrast = true; laterActor.Settings.Contrast = 3.f;
        auto& earlierActor = first->AddComponent<UPostProcessComponent>(); earlierActor.bUnbound = true;
        earlierActor.Settings.bOverride_Contrast = true; earlierActor.Settings.Contrast = 2.f;
        auto resolve = [](UWorld& world) { return world.ResolvePostProcessSettings({}, 0.f).Contrast; };
        check(resolve(*editor.editorWorld_) == 3.f, "equal-name volumes use saved actor order in editor");
        std::unique_ptr<UWorld> pie(editor.CopyWorld(*editor.editorWorld_, true));
        check(resolve(*pie) == 3.f, "equal-name volumes retain winner in PIE");
        const std::string saved = FWorldSerializer::Save(*editor.editorWorld_);
        std::unique_ptr<UWorld> loaded(FWorldSerializer::Load(saved));
        check(loaded && resolve(*loaded) == 3.f, "equal-name volumes retain winner after save/load");
        editor.RebuildActorNames(); editor.PushUndo(); earlierActor.Settings.Contrast = 4.f;
        editor.Undo();
        check(resolve(*editor.editorWorld_) == 3.f, "equal-name volumes retain winner after Undo");
    }
    template<class Check> static void CheckParentDeletion(Check check) {
        EditorEngine editor;
        editor.editorWorld_ = new UWorld;
        auto* parent = new AActor; parent->name = "Parent";
        auto* child = new AActor; child->name = "Child";
        auto* grandchild = new AActor; grandchild->name = "Grandchild";
        parent->SetActorLocation({9, 2, -3});
        parent->SetActorRotation({15, 25, 35});
        parent->SetActorScale(glm::vec3(2));
        child->SetActorLocation({1, 3, 2});
        child->SetActorRotation({5, 10, 20});
        child->SetActorScale(glm::vec3(0.5f));
        child->RootComponent->AttachTo(parent->RootComponent);
        grandchild->SetActorLocation({2, -1, 4});
        grandchild->RootComponent->AttachTo(child->RootComponent);
        // Deleting the last actor also exercises the existing selection clamp.
        editor.editorWorld_->Spawn(child);
        editor.editorWorld_->Spawn(grandchild);
        editor.editorWorld_->Spawn(parent);
        editor.RebuildActorNames();
        editor.selected_ = 2;
        const glm::mat4 childWorld = child->RootComponent->GetWorldMatrix();
        const glm::mat4 grandchildWorld = grandchild->RootComponent->GetWorldMatrix();
        const std::string before = FWorldSerializer::Save(*editor.editorWorld_);
        auto sameMatrix = [](const glm::mat4& a, const glm::mat4& b) {
            for (int c = 0; c != 4; ++c)
                for (int r = 0; r != 4; ++r)
                    if (std::abs(a[c][r] - b[c][r]) > 0.0001f) return false;
            return true;
        };
        editor.DeleteSelected();
        check(!child->RootComponent->attachParent &&
              grandchild->RootComponent->attachParent == child->RootComponent &&
              sameMatrix(childWorld, child->RootComponent->GetWorldMatrix()) &&
              sameMatrix(grandchildWorld, grandchild->RootComponent->GetWorldMatrix()),
              "editor parent deletion preserves child and descendant world transforms");
        check(editor.editorWorld_->GetScene().Actors == std::vector<AActor*>{child, grandchild} &&
              editor.actorNames_ == std::vector<std::string>{"Child", "Grandchild"} &&
              editor.selected_ == 1 && editor.undoStack_.size() == 1,
              "editor deletion synchronizes actor names selection and one undo snapshot");
        const std::string after = FWorldSerializer::Save(*editor.editorWorld_);
        editor.Undo();
        check(FWorldSerializer::Save(*editor.editorWorld_) == before &&
              editor.undoStack_.empty() && editor.redoStack_.size() == 1,
              "one production Undo restores deleted parent and original hierarchy");
        editor.Redo();
        check(FWorldSerializer::Save(*editor.editorWorld_) == after &&
              editor.actorNames_ == std::vector<std::string>{"Child", "Grandchild"},
              "production Redo restores parent deletion");
    }
};
int main() {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("Lua editor boot " + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "Content/Scripts");
    std::ofstream(root / "Content/Scripts/Boot.lua") <<
        "local count = 0\n"
        "function BeginPlay() Engine.Log('boot begin:' .. count) end\n"
        "function Tick() count = count + 1; Engine.Log('boot tick:' .. count) end\n"
        "function EndPlay() Engine.Log('boot end:' .. count) end\n";
    UWorld source; auto* actor = new ALight(); actor->name = "Ordered clone";
    actor->AddComponent<UScriptComponent>().SetScriptPath("Content/Scripts/Boot.lua");
    actor->SetMesh(new UMeshComponent());
    auto& second = actor->AddComponent<UScriptComponent>(); second.SetScriptPath("Content/Scripts/Boot.lua"); second.SetEnabled(false);
    actor->SetLightComponent(new PointLightComponent({.2f,.3f,.4f}, glm::vec3(5)));
    auto* box = new UBoxComponent(); box->velocity = {1,2,3}; actor->SetPhysics(box); source.Spawn(actor);
    FWorldSerializer::SaveToFile(source, (root / "Content/Startup.world").string().c_str());
    int failed = 0;
    auto check = [&](bool value, const char* name) { std::cout << (value ? "PASS " : "FAIL ") << name << std::endl; if (!value) ++failed; };
    FEditorDeletionTestAccess::CheckViewportPick(check);
    FEditorDeletionTestAccess::CheckFailedGameSpawn(check);
    FEditorDeletionTestAccess::CheckPostProcessHistory(check);
    FEditorDeletionTestAccess::CheckVolumeTieOrder(check);
    FEditorDeletionTestAccess::CheckParentDeletion(check);
    FEditorDeletionTestAccess::CheckRenderOverrideHistory(check);
    {
        EditorAdapter editor; editor.StartupName("Startup");
        std::ostringstream output; auto* prior = std::cout.rdbuf(output.rdbuf());
        editor.BootWorld(root.string()); std::cout.rdbuf(prior);
        check(!editor.StartupWorld() && output.str().find("boot begin") == std::string::npos, "actual editor boot never loads or begins hidden game world");
        bool cacheAvailable = true;
        try { editor.Scripts()->ClearScriptCache(); } catch (const std::logic_error&) { cacheAvailable = false; }
        check(cacheAvailable, "editor boot leaves no live instance blocking PIE cache reset");
        if (editor.StartupWorld()) editor.StartupWorld()->EndPlay();
        source.GetScene().renderOverrides.rayTracing=true;
        source.GetScene().renderOverrides.shadingModel=1;
        std::unique_ptr<UWorld> copy(editor.CopyWorld(source, true));
        check(copy->GetScene().renderOverrides.rayTracing == true && copy->GetScene().renderOverrides.shadingModel == 1,
              "production CopyWorld preserves render overrides for PIE and undo snapshots");
        auto* cloned = dynamic_cast<ALight*>(copy->GetScene().Actors[0]);
        bool ordered = cloned && cloned->Components().size() == actor->Components().size();
        for (size_t i = 0; ordered && i < actor->Components().size(); ++i) ordered = actor->Components()[i]->TypeName() == cloned->Components()[i]->TypeName();
        check(ordered && cloned->mesh && cloned->lightComp && cloned->physics && cloned->physics->velocity == glm::vec3(0), "production CopyWorld preserves mixed component order typed aliases and resets physics");
        check(ordered && dynamic_cast<UScriptComponent*>(cloned->Components()[2].get())->ScriptPath() == second.ScriptPath() && !cloned->Components()[2]->IsEnabled(), "multiple script clone configuration stays at original indices");
        {
            UWorld hierarchy;
            auto* original = new AActor();
            original->SetMesh(new UMeshComponent());
            original->SetPhysics(new UBoxComponent());
            original->AddComponent<UScriptComponent>();
            original->SetPhysics(nullptr);
            hierarchy.Spawn(original);
            std::unique_ptr<UWorld> copied(editor.CopyWorld(hierarchy));
            auto* result = copied->GetScene().Actors[0];
            bool sameOrder = result->Components().size() == original->Components().size();
            for (size_t i = 0; sameOrder && i < original->Components().size(); ++i)
                sameOrder = result->Components()[i]->TypeName() == original->Components()[i]->TypeName();
            const bool meshState = result->mesh && (result->mesh->GetRenderDirtyFlags() & RD_RenderState);
            copied->SendAllEndOfFrameUpdates();
            check(sameOrder && result->RootComponent == result->Components().back().get(),
                "CopyWorld preserves mesh script and final scene root ordering");
            check(meshState && copied->LastEndOfFrameStats().renderStateUpdates == 1,
                "cloned mesh schedules render state update on its first frame");
        }
        {
            UWorld hierarchy;
            auto* parent = new AActor();
            parent->SetMesh(new UMeshComponent());
            auto* replacement = new USceneComponent(); replacement->name = "Replacement";
            parent->SetRootComponent(replacement);
            auto* child = new AActor(); child->RootComponent->AttachTo(parent->mesh);
            hierarchy.Spawn(parent); hierarchy.Spawn(child);
            std::unique_ptr<UWorld> clonedHierarchy(editor.CopyWorld(hierarchy));
            const auto& actors = clonedHierarchy->GetScene().Actors;
            check(actors[1]->RootComponent->attachParent == actors[0]->mesh,
                "CopyWorld preserves attachment to non-root when source root follows other components");
        }
        const std::string authoredBeforePIE = FWorldSerializer::Save(source);
        for (int cycle = 0; cycle != 2; ++cycle)
        {
            std::unique_ptr<UWorld> pie(editor.CopyWorld(source, true));
            std::ostringstream lifecycle;
            prior = std::cout.rdbuf(lifecycle.rdbuf());
            pie->SetScriptSubsystem(editor.Scripts());
            pie->BeginPlay();
            pie->Tick(0.25f);
            pie->EndPlay();
            std::cout.rdbuf(prior);
            const std::string callbacks = lifecycle.str();
            check(callbacks.find("boot begin:0") != std::string::npos &&
                  callbacks.find("boot tick:1") != std::string::npos &&
                  callbacks.find("boot end:1") != std::string::npos,
                cycle == 0 ? "first production PIE helper cycle runs fresh lifecycle" :
                             "second production PIE helper cycle runs fresh lifecycle");
            bool released = true;
            try { editor.Scripts()->ClearScriptCache(); }
            catch (const std::logic_error&) { released = false; }
            check(released && FWorldSerializer::Save(source) == authoredBeforePIE,
                cycle == 0 ? "first PIE Stop releases runtime and preserves edit world" :
                             "second PIE Stop releases runtime and preserves edit world");
        }
    }
    {
        BootAdapter<Engine> game; game.StartupName("Startup");
        std::ostringstream output; auto* prior = std::cout.rdbuf(output.rdbuf());
        game.BootWorld(root.string()); std::cout.rdbuf(prior);
        check(game.StartupWorld() && output.str().find("boot begin") != std::string::npos, "same boot path starts standalone world relative to supplied project root");
        if (game.StartupWorld()) game.StartupWorld()->EndPlay();
    }
    {
        const fs::path file=root / "Content" / fs::path(L"\ud55c\uae00.world");
        UWorld authored; auto* marker=new AActor(); marker->name="Unicode startup"; authored.Spawn(marker);
        const bool wrote=FWorldSerializer::SaveToFile(authored,file);
        check(wrote,"write Unicode startup world using native path");
        BootAdapter<Engine> game; game.StartupName(u8"\ud55c\uae00"); game.BootWorld(root.string());
        check(game.StartupWorld() && !game.StartupWorld()->GetScene().Actors.empty() &&
              game.StartupWorld()->GetScene().Actors[0]->name=="Unicode startup",
              "Game loads UTF-8 startup world name");
        if (game.StartupWorld()) game.StartupWorld()->EndPlay();
    }
    fs::remove_all(root);
    return failed ? 1 : 0;
}
