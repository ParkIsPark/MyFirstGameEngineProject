
#ifndef GAME_BUILD
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "EditorEngine.h"
#include "UI/FEditorPanels.h"
#include "DeveloperSettingsPanel.h"
#include "TickableEditorObject.h"

#include <GL/glew.h>
#define GLFW_DLL
#include <GLFW/glfw3.h>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "ImGuizmo.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include "UMesh.h"
#include "UMaterial.h"
#include "UMeshComponent.h"
#include "AActor.h"
#include "ACamera.h"
#include "UScene.h"
#include "URay.h"
#include "UPrimitiveComponent.h"
#include "USphereComponent.h"
#include "UBoxComponent.h"
#include "UPhysicsWorld.h"
#include "ALight.h"
#include "PointLightComponent.h"
#include "EnvironmentLightComponent.h"
#include "LightComponent.h"
#include "FWorldSerializer.h"
#include "UObjImporter.h"
#include "UFbxImporter.h"
#include "FFileDialog.h"
#include "FEditorAssetWorkflow.h"
#include "FProcess.h"
#include "FIniFile.h"
#include "FRenderQualitySettings.h"
#include "FRenderQualityCVars.h"
#include "FConsoleManager.h"
#include "../Script/UScriptComponent.h"
#include "../Script/UScriptSubsystem.h"

#include <cstdio>
#include <cctype>
#include <cmath>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <functional>
#include "stb_image.h"          // declaration only; impl lives in USkyHDRI.cpp

void EditorEngine::TickEditorObjects(float dt) {
#ifndef GAME_BUILD
    FTickableEditorObject::TickObjects(dt);
#else
    (void)dt;
#endif
}

namespace {
    EditorEngine* gQualityEditor = nullptr;
    const char* kShading[] = { "Flat", "Gouraud", "Phong" };
    const char* kBackends[] = { "Auto", "Compatible", "Compute" };

    int BackendIndex(ERayTracingBackend backend)
    {
        if (backend == ERayTracingBackend::CompatibleGL33) return 1;
        if (backend == ERayTracingBackend::ComputeGL43) return 2;
        return 0;
    }

    ERayTracingBackend BackendFromIndex(int index)
    {
        if (index == 1) return ERayTracingBackend::CompatibleGL33;
        if (index == 2) return ERayTracingBackend::ComputeGL43;
        return ERayTracingBackend::Auto;
    }

    // Load an image file into a Material's CPU diffuse texture (used by the CPU
    // raster's SampleDiffuse). stb impl is in USkyHDRI.cpp.
    bool LoadMaterialTexture(Material& m, const std::string& path)
    {
        int w = 0, h = 0, n = 0;
        stbi_set_flip_vertically_on_load(0);
        unsigned char* d = stbi_load(path.c_str(), &w, &h, &n, 0);
        if (!d) { std::printf("[Editor] texture load failed: %s\n", path.c_str()); return false; }
        m.texData.assign(d, d + (size_t)w * h * n);
        m.texWidth = w; m.texHeight = h; m.texChannels = n;
        m.diffuseTexPath = path;
        stbi_image_free(d);
        m.MarkRuntimeDirty();
        std::printf("[Editor] texture %s (%dx%d, %dch)\n", path.c_str(), w, h, n);
        return true;
    }
}

EditorEngine::~EditorEngine()
{
    FinalizeShapePreview();
    OnStop();
    if (gQualityEditor == this) gQualityEditor = nullptr;
    developerOverride_.Shutdown();
    worldRenderer_.Shutdown();
    viewportTarget_.Release();
    if (imguiReady_)
    {
        uiFrame_.Shutdown();
    }
    if (pieWorld_) { delete pieWorld_; pieWorld_ = nullptr; }
    for (UWorld* w : undoStack_) delete w;
    for (UWorld* w : redoStack_) delete w;
    delete clipboard_;
    DetachRenderScene();                     // before the active world is destroyed
    delete editorWorld_;
}

// ---------------------------------------------------------------------------
void EditorEngine::SaveWorld()
{
    FinalizeShapePreview();
    const std::filesystem::path path = PrepareEditorWorldSavePath(contentDir_, worldName_);
    if (FWorldSerializer::SaveToFile(*editorWorld_, path.string().c_str())) savedRevision_ = revision_;
    content_.clear();          // refresh so the new .world shows in the browser
    ScanContent();
    std::printf("[Editor] Saved %s\n", path.string().c_str());
}

void EditorEngine::RebuildActorNames()
{
    actorNames_.clear();
    for (AActor* a : editorWorld_->GetScene().Actors)
    {
        std::string n = a->name;
        if (n.empty()) n = dynamic_cast<ALight*>(a) ? "Light" : (a->mesh ? "Mesh" : "Actor");
        actorNames_.push_back(n);
    }
}

void EditorEngine::SetEditorWorld(UWorld* w, const std::string& name)
{
    if (!w) return;
    FinalizeShapePreview();
    detailsLocked_ = false; detailsLockedActor_ = nullptr;
    detailsNameActor_ = detailsDisplayedActor_ = nullptr; detailsNameEditing_ = false;
    scriptValidation_.clear();
    if (playing_) OnStop();                  // leave PIE before swapping worlds
    DetachRenderScene();
    delete editorWorld_;
    editorWorld_ = w;
    AttachRenderScene(editorWorld_);
    renderedWorld_ = nullptr;
    worldName_   = name;
    RebuildActorNames();
    selected_    = editorWorld_->GetScene().Actors.empty() ? -1 : 0;

    // Adopt the loaded world's camera into the editor fly-cam state.
    ACamera& cam = editorWorld_->GetCamera();
    camEye_   = cam.eye;
    camYaw_   = cam.yaw;
    camPitch_ = cam.pitch;

}

void EditorEngine::ClearHistory()
{
    for (UWorld* w : undoStack_) delete w;
    for (UWorld* w : redoStack_) delete w;
    undoStack_.clear();
    redoStack_.clear();
    undoRevisions_.clear(); redoRevisions_.clear();
}

void EditorEngine::PushUndo()
{
    FinalizeShapePreview();
    if (!editorWorld_) return;
    undoRevisions_.push_back(revision_);
    revision_ = nextRevision_++;
    undoStack_.push_back(CopyWorld(*editorWorld_));     // lossless in-memory snapshot
    if (undoStack_.size() > 64) { delete undoStack_.front(); undoStack_.erase(undoStack_.begin()); undoRevisions_.erase(undoRevisions_.begin()); }
    for (UWorld* w : redoStack_) delete w;
    redoStack_.clear(); redoRevisions_.clear();        // a new edit forks the timeline
}

// View settings (camera + render features/shading) are NOT part of undo history:
// moving the camera or changing render features must not be reverted by Ctrl+Z, and
// undoing an edit must not jump the camera. Capture them before a snapshot swap
// and restore after.
void EditorEngine::Undo()
{
    FinalizeShapePreview();
    if (undoStack_.empty() || !editorWorld_) return;
    const glm::vec3 eye = camEye_; const float yaw = camYaw_, pit = camPitch_;
    const FRenderFeatures features = editorWorld_->GetScene().renderFeatures;
    const int sm = editorWorld_->GetScene().shadingModel;
    redoRevisions_.push_back(revision_);
    revision_ = undoRevisions_.back(); undoRevisions_.pop_back();
    redoStack_.push_back(CopyWorld(*editorWorld_));     // current -> redo
    UWorld* prev = undoStack_.back(); undoStack_.pop_back();
    SetEditorWorld(prev, worldName_);                   // adopts prev (takes ownership)
    camEye_ = eye; camYaw_ = yaw; camPitch_ = pit;
    editorWorld_->GetScene().renderFeatures = features;
    editorWorld_->GetScene().shadingModel = sm;
}

void EditorEngine::Redo()
{
    FinalizeShapePreview();
    if (redoStack_.empty() || !editorWorld_) return;
    const glm::vec3 eye = camEye_; const float yaw = camYaw_, pit = camPitch_;
    const FRenderFeatures features = editorWorld_->GetScene().renderFeatures;
    const int sm = editorWorld_->GetScene().shadingModel;
    undoRevisions_.push_back(revision_);
    revision_ = redoRevisions_.back(); redoRevisions_.pop_back();
    undoStack_.push_back(CopyWorld(*editorWorld_));     // current -> undo
    UWorld* next = redoStack_.back(); redoStack_.pop_back();
    SetEditorWorld(next, worldName_);                   // adopts next (takes ownership)
    camEye_ = eye; camYaw_ = yaw; camPitch_ = pit;
    editorWorld_->GetScene().renderFeatures = features;
    editorWorld_->GetScene().shadingModel = sm;
}

void EditorEngine::NewWorld()
{
    UWorld* world = new UWorld();
    world->GetScene().renderFeatures = proj_.defaultRenderFeatures;
    SetEditorWorld(world, "Untitled");
    ClearHistory();
    revision_ = nextRevision_++; savedRevision_ = revision_;
}

void EditorEngine::LoadWorld(const std::string& path)
{
    UWorld* w = FWorldSerializer::LoadFromFile(path.c_str(), proj_.defaultRenderFeatures);
    if (!w) { std::printf("[Editor] Load failed: %s\n", path.c_str()); return; }
    const std::string worldName = EditorWorldNameFromPath(contentDir_, path).generic_string();
    SetEditorWorld(w, worldName);

    // Reload CPU diffuse textures from their serialized paths (pixels aren't saved).
    auto reload = [](Material& m) { if (!m.diffuseTexPath.empty() && m.texData.empty()) LoadMaterialTexture(m, m.diffuseTexPath); };
    for (AActor* act : editorWorld_->GetScene().Actors)
        if (UMeshComponent* mc = act->mesh)
        { if (mc->hasMaterialOverride) reload(mc->materialOverride); }

    ClearHistory();
    revision_ = nextRevision_++; savedRevision_ = revision_;                          // a freshly opened world starts clean
    std::printf("[Editor] Loaded %s (%d actors)\n", path.c_str(),
                (int)editorWorld_->GetScene().Actors.size());
}

AActor* EditorEngine::AddActor(const char* type, const std::string& name)
{
    PushUndo();                              // capture pre-add state
    // Spawn ~8 units in front of the editor camera so it lands in view.
    ACamera& cam = editorWorld_->GetCamera();
    glm::vec3 fwd = -cam.w;
    if (glm::length(fwd) < 0.1f) fwd = glm::vec3(0, 0, -1);
    const glm::vec3 pos = cam.eye + glm::normalize(fwd) * 8.0f;

    AActor* a = nullptr;
    std::string t = type;
    if (t == "Light")
    {
        a = new ALight(new PointLightComponent(glm::vec3(1.0f), glm::vec3(1.0f)));
    }
    else if (t == "EnvLight")
    {
        a = new ALight(new EnvironmentLightComponent(glm::vec3(1.0f), glm::vec3(1.0f)));
    }
    else if (t == "Cube" || t == "Sphere" || t == "Plane")
    {
        const char* ref = t == "Cube" ? "/Engine/BasicShapes/Cube.mesh" :
                          t == "Plane" ? "/Engine/BasicShapes/Plane.mesh" :
                                         "/Engine/BasicShapes/Sphere.mesh";
        UMesh* mesh = UMesh::Resolve(ref);
        a = new AActor();
        UMeshComponent* mc = new UMeshComponent();
        mc->mesh = mesh;
        mc->meshRef = ref;
        mc->hasMaterialOverride = true;
        mc->materialOverride.kd        = glm::vec3(0.7f);
        mc->materialOverride.ks        = glm::vec3(0.4f);
        mc->materialOverride.shininess = 32.0f;
        a->SetMesh(mc);
    }
    else  // "Empty" / "Actor"
    {
        a = new AActor();
    }
    a->name = name;
    a->SetActorLocation(pos);
    editorWorld_->Spawn(a);
    actorNames_.push_back(name);
    selected_ = (int)editorWorld_->GetScene().Actors.size() - 1;
    return a;
}

void EditorEngine::CopySelected()
{
    FinalizeShapePreview();
    auto& actors = editorWorld_->GetScene().Actors;
    if (selected_ < 0 || selected_ >= (int)actors.size()) return;
    delete clipboard_;
    clipboard_ = CloneActor(actors[selected_]);    // detached clone (not spawned)
    std::printf("[Editor] copied '%s'\n", clipboard_->name.c_str());
}

void EditorEngine::PasteClipboard()
{
    if (!clipboard_) return;
    PushUndo();
    AActor* a = CloneActor(clipboard_);
    a->SetActorLocation(a->GetActorLocation() + glm::vec3(1.0f, 0.0f, 0.0f));  // offset so it's visible
    editorWorld_->Spawn(a);
    actorNames_.push_back(a->name.empty() ? "Actor" : a->name);
    selected_ = (int)editorWorld_->GetScene().Actors.size() - 1;
}

void EditorEngine::DeleteSelected()
{
    DeleteActorAt(selected_);
}

void EditorEngine::DeleteActorAt(int index)
{
    if (playing_ || !editorWorld_) return;
    auto& actors = editorWorld_->GetScene().Actors;
    if (index < 0 || index >= (int)actors.size()) return;
    PushUndo();

    AActor* removed = actors[index];
    if (detailsLockedActor_ == removed) { detailsLocked_ = false; detailsLockedActor_ = nullptr; }
    if (detailsNameActor_ == removed) { detailsNameActor_ = nullptr; detailsNameEditing_ = false; }
    if (detailsDisplayedActor_ == removed) { detailsDisplayedActor_ = nullptr; scriptValidation_.clear(); }
    // Capture every surviving actor attached to a scene node owned by the
    // removed actor before changing any links. Descendants keep their parents.
    std::vector<std::pair<AActor*, glm::mat4>> children;
    for (AActor* actor : actors)
    {
        USceneComponent* parent = actor->RootComponent->attachParent;
        if (actor != removed && parent && parent->GetOwner() == removed)
            children.emplace_back(actor, actor->RootComponent->GetWorldMatrix());
    }
    for (const auto& child : children)
    {
        glm::vec3 location, rotation, scale;
        // Match the gizmo's TRS convention. Shear and reflected scales share
        // its decomposition limits; no general affine transform is stored.
        ImGuizmo::DecomposeMatrixToComponents(glm::value_ptr(child.second),
                                              &location.x, &rotation.x, &scale.x);
        child.first->RootComponent->Detach();
        child.first->SetActorLocation(location);
        child.first->SetActorRotation(rotation);
        child.first->SetActorScale(scale);
    }

    editorWorld_->Destroy(removed);
    actorNames_.erase(actorNames_.begin() + index);
    if (selected_ >= (int)actors.size()) selected_ = (int)actors.size() - 1;
}

void EditorEngine::ImportAsset(const std::string& path)
{
    if (playing_) return;
    namespace fs = std::filesystem;
    const fs::path assetPath(path);
    std::string ext = assetPath.extension().string();
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    const std::string stem = assetPath.stem().string();

    if (ext == ".world") { LoadWorld(path); return; }

    // Copy the source into Content/ so the project still resolves it next launch,
    // then load from (and reference) the in-Content copy.
    const std::string local = CopyToContent(path);
    UMesh* mesh = LoadMeshFile(local);
    if (!mesh) { std::printf("[Editor] Import failed: %s\n", path.c_str()); return; }

    PushUndo();                              // capture pre-import state

    AActor* a = new AActor();
    a->name = stem;
    UMeshComponent* mc = new UMeshComponent();
    mc->mesh = mesh;
    mc->meshRef = local;                      // in-Content path (round-trips on reload)
    a->SetMesh(mc);

    // Auto-frame: imported meshes keep their raw coordinates, which may be far
    // from the origin and at any scale (a downloaded model can be huge/tiny/
    // off-center -> invisible at a fixed spawn). Compute the mesh AABB and place
    // the actor so the mesh centroid lands ~8 units ahead, scaled to ~3 units.
    glm::vec3 mn(1e30f), mx(-1e30f);
    for (const Vertex& v : mesh->vertices) { mn = glm::min(mn, v.position); mx = glm::max(mx, v.position); }
    glm::vec3 center(0.0f); float scale = 1.0f;
    if (!mesh->vertices.empty())
    {
        center = (mn + mx) * 0.5f;
        const float extent = glm::max(mx.x - mn.x, glm::max(mx.y - mn.y, mx.z - mn.z));
        if (extent > 1e-4f) scale = 3.0f / extent;
    }
    ACamera& cam = editorWorld_->GetCamera();
    glm::vec3 fwd = -cam.w; if (glm::length(fwd) < 0.1f) fwd = glm::vec3(0, 0, -1);
    const glm::vec3 spawn = cam.eye + glm::normalize(fwd) * 8.0f;
    a->SetActorScale(glm::vec3(scale));
    a->SetActorLocation(spawn - center * scale);   // centroid -> spawn point

    editorWorld_->Spawn(a);
    actorNames_.push_back(stem);
    selected_ = (int)editorWorld_->GetScene().Actors.size() - 1;
    content_.clear(); ScanContent();          // show the newly copied asset
    std::printf("[Editor] Imported %s -> %s (%d tris, fit scale %.3g)\n",
                path.c_str(), local.c_str(), mesh->triangleCount(), scale);
}

// Mesh assets and procedural descriptors share the Resolve cache.
UMesh* EditorEngine::LoadMeshFile(const std::string& path)
{
    return UMesh::Resolve(path);
}

AActor* EditorEngine::CloneActor(AActor* sa, bool resetPhysics)
{
    auto* sourceLight = dynamic_cast<ALight*>(sa);
    std::unique_ptr<AActor> destination(sourceLight ? static_cast<AActor*>(new ALight()) : new AActor());
    AActor* da = destination.get();

    da->name = sa->name;
    da->PrimaryActorTick.TickGroup = sa->PrimaryActorTick.TickGroup;
    da->PrimaryActorTick.TickInterval = sa->PrimaryActorTick.TickInterval;
    da->PrimaryActorTick.bCanEverTick = sa->PrimaryActorTick.bCanEverTick;
    da->PrimaryActorTick.bTickEvenWhenPaused = sa->PrimaryActorTick.bTickEvenWhenPaused;
    da->PrimaryActorTick.bStartWithTickEnabled = sa->PrimaryActorTick.bStartWithTickEnabled;
    da->CustomTimeDilation = sa->CustomTimeDilation;
    // Copy the RELATIVE transform directly (not GetActorLocation, which is world):
    // parented actors must keep their local transform so re-attaching reproduces
    // the same world position. CopyWorld re-establishes the parent links below.
    da->RootComponent->relLocation = sa->RootComponent->relLocation;
    da->RootComponent->relRotation = sa->RootComponent->relRotation;
    da->RootComponent->relScale    = sa->RootComponent->relScale;
    da->RootComponent->UpdateComponentToWorld();

    std::vector<std::pair<USceneComponent*, USceneComponent*>> sceneCopies;
    for (const auto& source : sa->Components())
    {
        std::unique_ptr<UActorComponent> copy;
        if (auto* c = dynamic_cast<UScriptComponent*>(source.get())) copy = std::make_unique<UScriptComponent>(*c);
        else if (auto* c = dynamic_cast<UMeshComponent*>(source.get())) copy = std::make_unique<UMeshComponent>(*c);
        else if (auto* c = dynamic_cast<PointLightComponent*>(source.get())) copy = std::make_unique<PointLightComponent>(*c);
        else if (auto* c = dynamic_cast<EnvironmentLightComponent*>(source.get())) copy = std::make_unique<EnvironmentLightComponent>(*c);
        else if (auto* c = dynamic_cast<LightComponent*>(source.get())) copy = std::make_unique<LightComponent>(*c);
        else if (auto* c = dynamic_cast<USphereComponent*>(source.get())) copy = std::make_unique<USphereComponent>(*c);
        else if (auto* c = dynamic_cast<UBoxComponent*>(source.get())) copy = std::make_unique<UBoxComponent>(*c);
        else if (auto* c = dynamic_cast<USceneComponent*>(source.get())) copy = std::make_unique<USceneComponent>(*c);
        if (!copy) throw std::runtime_error("Cannot clone unsupported Actor component");
        if (auto* physics = dynamic_cast<UShapeComponent*>(copy.get()))
        {
            if (resetPhysics) physics->velocity = glm::vec3(0.0f);
            physics->force = glm::vec3(0.0f);
            physics->isGrounded = false;
        }
        auto* raw = copy.get();
        if (dynamic_cast<UMeshComponent*>(raw)) raw->MarkRenderStateDirty();
        da->AdoptComponent(raw);
        if (source.get() == sa->RootComponent) da->SetRootComponent(static_cast<USceneComponent*>(raw));
        if (source.get() == sa->mesh) da->mesh = static_cast<UMeshComponent*>(raw);
        if (source.get() == sa->physics) da->physics = static_cast<UShapeComponent*>(raw);
        if (sourceLight && source.get() == sourceLight->lightComp)
            static_cast<ALight*>(da)->lightComp = static_cast<LightComponent*>(raw);
        copy.release();
        if (auto* srcScene = dynamic_cast<USceneComponent*>(source.get()))
            sceneCopies.emplace_back(srcScene, static_cast<USceneComponent*>(raw));
    }
    for (size_t i = 0; i < sceneCopies.size(); ++i)
    {
        if (sceneCopies[i].first == sa->RootComponent) continue;
        auto* parent = sceneCopies[i].first->attachParent;
        sceneCopies[i].second->Detach();
        for (const auto& entry : sceneCopies)
            if (entry.first == parent) { sceneCopies[i].second->AttachTo(entry.second); break; }
    }
    return destination.release();
}

UWorld* EditorEngine::CopyWorld(UWorld& src, bool resetPhysics)
{
    auto destination = std::make_unique<UWorld>();
    UWorld* dst = destination.get();
    dst->TimeDilation = src.TimeDilation;
    dst->GetScene().shadingModel = src.GetScene().shadingModel;
    dst->GetScene().renderFeatures = src.GetScene().renderFeatures;
    dst->GetScene().skyHDRI      = src.GetScene().skyHDRI;
    dst->GetCamera() = src.GetCamera();                 // value copy of all camera fields
    dst->GetPhysics() = src.GetPhysics();               // floor/gravity settings

    // Clone actors, remembering src->dst so the scene-graph hierarchy survives.
    std::vector<AActor*> srcActors = src.GetScene().Actors;
    std::vector<AActor*> dstActors;
    dstActors.reserve(srcActors.size());
    for (AActor* sa : srcActors)
    {
        std::unique_ptr<AActor> da(CloneActor(sa, resetPhysics));
        dst->Spawn(da.get());
        dstActors.push_back(da.release());
    }
    for (size_t i = 0; i < srcActors.size(); ++i)       // re-link parents by position
    {
        USceneComponent* sp = srcActors[i]->RootComponent->attachParent;
        if (!sp || !sp->GetOwner()) continue;
        for (size_t j = 0; j < srcActors.size(); ++j)
            if (srcActors[j] == sp->GetOwner()) {
                const auto& sourceComponents = srcActors[j]->Components();
                const auto& destinationComponents = dstActors[j]->Components();
                for (size_t k = 0; k < sourceComponents.size(); ++k)
                    if (sourceComponents[k].get() == sp) {
                        dstActors[i]->RootComponent->AttachTo(static_cast<USceneComponent*>(destinationComponents[k].get()));
                        break;
                    }
                break;
            }
    }
    return destination.release();
}

void EditorEngine::OnPlay()
{
    if (playing_ || !editorWorld_) return;
    FinalizeShapePreview();
    std::unique_ptr<UWorld> candidate(CopyWorld(*editorWorld_, /*resetPhysics=*/true));
    // No forced floor: bodies fall freely unless the world enables one (a Plane
    // actor with a Box collider can serve as ground).
    candidate->SetScriptSubsystem(subsystems_.Get<UScriptSubsystem>());
    candidate->BeginPlay();
    pieWorld_ = candidate.release();
    AttachRenderScene(pieWorld_);
    renderedWorld_ = nullptr;
    if (gQualityEditor == this) gameRS_ = FRenderQualityCVars::Read("Game");
    playing_ = true;
}

void EditorEngine::OnShutdown()
{
    OnStop();
    if (gQualityEditor == this) gQualityEditor = nullptr;
    developerOverride_.Shutdown();
    worldRenderer_.Shutdown();
    viewportTarget_.Release();
}

void EditorEngine::OnStop()
{
    if (pieWorld_) {
        pieWorld_->EndPlay();
        DetachRenderScene();
        delete pieWorld_;
        pieWorld_ = nullptr;
        AttachRenderScene(editorWorld_);
        renderedWorld_ = nullptr;
    }
    playing_ = false;
    if (gQualityEditor == this) gameRS_ = FRenderQualityCVars::Read("Game");
}

void EditorEngine::LaunchGameProcess()
{
    FinalizeShapePreview();
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(contentDir_, ec);
    const std::string tmp = contentDir_ + "/__pie.world";       // standalone snapshot
    FWorldSerializer::SaveToFile(*editorWorld_, tmp.c_str());

    const std::string exe = FProcess::ExecutablePath();
    if (exe.empty()) { std::printf("[Editor] cannot resolve exe path\n"); return; }
    const bool ok = FProcess::LaunchDetached(exe, "--game \"" + tmp + "\"");
    std::printf("[Editor] Launch game (new window): %s\n", ok ? "ok" : "FAILED");
}

void EditorEngine::OnStartup()
{
    uiFrame_.Init(window_);
    imguiReady_ = true;

    worldRenderer_.Init();

    FRenderQualityCVars::Register("Editor");
    FRenderQualityCVars::Register("Game");
    gQualityEditor = this;
    static bool sinkRegistered = false;
    if (!sinkRegistered) {
        FConsoleManager::Get().RegisterConsoleVariableSink([] {
            if (gQualityEditor) {
                gQualityEditor->editorRS_ = FRenderQualityCVars::Read("Editor");
                if (!gQualityEditor->playing_)
                    gQualityEditor->gameRS_ = FRenderQualityCVars::Read("Game");
            }
        });
        sinkRegistered = true;
    }
    LoadRenderSettings();
    developerSettings_ = FDeveloperSettings::Load();
    if (!developerOverride_.Apply(developerSettings_.legacyOverride))
        developerSettings_.legacyOverride = developerOverride_.ActiveOverride();
    // First launch creates the canonical local file; a rejected existing file
    // remains available for diagnosis until the user changes settings.
    std::error_code developerSettingsError;
    if (!std::filesystem::exists("Config/DeveloperSettings.ini", developerSettingsError) && !developerSettingsError)
        developerSettings_.Save();
    editorWorld_ = new UWorld();
    editorWorld_->GetScene().renderFeatures = proj_.defaultRenderFeatures;
    ScanContent();

    // Boot into the configured DefaultWorld (Project Settings) if it exists,
    // otherwise keep the newly created world empty.
    std::string def;
    { FIniFile ini; if (ini.LoadFromFile("Setting/DefaultEngine.ini")) def = ini.GetString("Startup", "DefaultWorld", ""); }
    const std::string defPath = def.empty() ? std::string() : contentDir_ + "/" + def + ".world";
    if (!def.empty() && std::filesystem::exists(defPath)) LoadWorld(defPath);
    AttachRenderScene(editorWorld_);         // no-op when LoadWorld already attached it

    // OS drag-drop of .obj/.fbx/.world files -> import into the editor world.
    glfwSetDropCallback(window_, &EditorEngine::dropTrampoline);
}

void EditorEngine::dropTrampoline(GLFWwindow* win, int count, const char** paths)
{
    auto* self = static_cast<EditorEngine*>(glfwGetWindowUserPointer(win));
    if (!self) return;
    for (int i = 0; i < count; ++i) self->ImportAsset(paths[i]);
}

void EditorEngine::ScanContent()
{
    namespace fs = std::filesystem;
    const char* dirs[] = { "Content", "bin/Content", "../bin/Content" };
    contentFolders_.clear();
    for (const char* d : dirs)
    {
        std::error_code ec;
        if (!fs::is_directory(d, ec)) continue;
        contentDir_ = d;
        content_ = DiscoverEditorContent(d);
        contentFolders_.clear();
        const fs::path root = fs::absolute(fs::path(d), ec).lexically_normal();
        if (!ec) {
            bool safeRoot = true;
            fs::path part = root.root_path();
            for (const auto& component : root.relative_path()) {
                part /= component;
                const DWORD attrs = GetFileAttributesW(part.c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) { safeRoot = false; break; }
            }
            if (safeRoot) {
                contentFolders_.push_back({});
                for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; it != end && !ec; it.increment(ec)) {
                    const DWORD attrs = GetFileAttributesW(it->path().c_str());
                    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) { it.disable_recursion_pending(); continue; }
                    if (attrs & FILE_ATTRIBUTE_DIRECTORY) contentFolders_.push_back(it->path().lexically_relative(root));
                }
                std::sort(contentFolders_.begin(), contentFolders_.end());
            }
        }
        break;                                   // first existing dir wins
    }
}

// Copy an imported file into Content/ (best-effort, never throws). OBJ sidecars
// (.mtl + the textures it references) are copied too so the mesh keeps its
// material on reload. Returns the in-Content path; falls back to the original.
std::string EditorEngine::CopyToContent(const std::string& src)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (src.empty()) return src;
    fs::path sp(src);
    if (!fs::exists(sp, ec) || !fs::is_regular_file(sp, ec)) return src;   // descriptor/missing

    const fs::path destDir = fs::path(contentDir_);
    bool copied = false;
    std::string copyError;
    const fs::path localAsset = CopyEditorAssetToContent(sp, destDir, copied, copyError);
    if (localAsset.empty()) return src;
    // Existing nested Content assets retain their complete identity. In
    // particular, do not flatten Content/Textures/Foo.png onto Content/Foo.png.
    if (!copied) return localAsset.generic_string();

    auto copyOne = [&](const fs::path& from) -> bool {
        if (from.empty()) return false;
        std::error_code e;
        if (!fs::exists(from, e)) return false;
        fs::copy_file(from, destDir / from.filename(), fs::copy_options::overwrite_existing, e);
        return !e;
    };

    std::string ext = sp.extension().string();
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    if (ext == ".obj")
    {
        const fs::path srcDir = sp.parent_path();
        std::ifstream of(sp);
        std::string line;
        while (std::getline(of, line))             // find mtllib references
        {
            std::istringstream ls(line); std::string tok; ls >> tok;
            if (tok != "mtllib") continue;
            std::string mtlName;
            while (ls >> mtlName)                   // a line may list several
            {
                const fs::path mtl = srcDir / mtlName;
                if (!copyOne(mtl)) continue;
                std::ifstream mf(mtl);              // copy textures the .mtl maps
                std::string mline;
                while (std::getline(mf, mline))
                {
                    std::istringstream ms(mline); std::string mt; ms >> mt;
                    if (mt.rfind("map_", 0) != 0 && mt != "bump" && mt != "disp") continue;
                    std::string texName; std::getline(ms, texName);
                    // last whitespace token = the file (skip option flags like -bm)
                    size_t sp2 = texName.find_last_of(" \t");
                    if (sp2 != std::string::npos) texName = texName.substr(sp2 + 1);
                    size_t a = texName.find_first_not_of(" \t\r\n");
                    if (a != std::string::npos) copyOne(srcDir / texName.substr(a));
                }
            }
        }
    }
    return localAsset.generic_string();
}

void EditorEngine::SetActorParent(AActor* child, AActor* parent)
{
    if (!child || child == parent) return;
    USceneComponent* newParent = parent ? parent->RootComponent : nullptr;
    if (child->RootComponent->attachParent == newParent) return;   // no-op
    // Reject cycles: the new parent must not be the child or one of its descendants.
    for (USceneComponent* p = newParent; p; p = p->attachParent)
        if (p == child->RootComponent) return;

    PushUndo();
    USceneComponent& rc = *child->RootComponent;
    const glm::vec3 worldPos = rc.GetWorldLocation();      // keep world position
    rc.AttachTo(parent ? parent->RootComponent : nullptr);
    if (parent)
        rc.relLocation = glm::vec3(glm::inverse(parent->RootComponent->GetWorldMatrix())
                                   * glm::vec4(worldPos, 1.0f));
    else
        rc.relLocation = worldPos;
    rc.UpdateComponentToWorld();
}

void FEditorViewportClient::Draw(FSceneRenderer& renderer) { engine_.RenderViewport(renderer); }
void EditorEngine::Render()
{
    if (!imguiReady_) return;
    viewportClient_.Draw(worldRenderer_);
    uiFrame_.BeginFrame();
    DrawUI();
    uiFrame_.EndFrame();
}

void EditorEngine::FilterWorldInput(FInputState& input)
{
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput || (!viewportFocused_ && io.WantCaptureKeyboard))
        input.ClearKeyboard();
    if (!flying_)
        input.ClearMouse();
}

// ---------------------------------------------------------------------------
void EditorEngine::DrawUI()
{
    FEditorMenuBar(*this).Draw();   // BeginMainMenuBar shrinks the viewport work area below

    // Keyboard shortcuts (editor only; ignore while typing in a text field).
    {
        ImGuiIO& io = ImGui::GetIO();
        if (!playing_ && io.KeyCtrl && !io.WantTextInput)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Z, false)) Undo();
            if (ImGui::IsKeyPressed(ImGuiKey_Y, false)) Redo();
            if (ImGui::IsKeyPressed(ImGuiKey_S, false)) SaveWorld();
            if (ImGui::IsKeyPressed(ImGuiKey_C, false)) CopySelected();
            if (ImGui::IsKeyPressed(ImGuiKey_V, false)) PasteClipboard();
        }
        if (!playing_ && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            DeleteSelected();
    }

    ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImGuiWindowFlags barFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings;
    const bool narrowToolbar = vp->WorkSize.x < 1100.0f;
    const ImGuiWindowFlags toolbarFlags = narrowToolbar
        ? (barFlags & ~ImGuiWindowFlags_NoScrollbar) | ImGuiWindowFlags_HorizontalScrollbar
        : barFlags;
    if (ImGui::BeginViewportSideBar("##Toolbar", vp, ImGuiDir_Up, narrowToolbar ? 60.0f : 46.0f, toolbarFlags)) FEditorToolbar(*this).Draw();
    ImGui::End();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 3));
    if (ImGui::BeginViewportSideBar("##StatusBar", vp, ImGuiDir_Down, 24.0f, barFlags))
        FEditorStatusBar(*this).Draw();
    ImGui::End();
    ImGui::PopStyleVar();

    const ImGuiID dockId = ImGui::GetID("EditorDockSpace");
    bool focusContent = false;
    if ((resetLayout_ || !ImGui::DockBuilderGetNode(dockId)) && vp->WorkSize.x > 0 && vp->WorkSize.y > 0)
    {
        resetLayout_ = false; focusContent = true;
        ImGui::DockBuilderRemoveNode(dockId);
        ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockId, vp->WorkSize);
        ImGuiID center = dockId, left, right, bottom;
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, std::clamp(260.f / vp->WorkSize.x, 0.05f, 0.45f), &left, &center);
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, std::clamp(320.f / std::max(1.f, vp->WorkSize.x - std::min(260.f, vp->WorkSize.x * 0.45f)), 0.05f, 0.45f), &right, &center);
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, std::clamp(236.f / vp->WorkSize.y, 0.05f, 0.45f), &bottom, &center);
        ImGui::DockBuilderDockWindow(u8"\ue106 World Outliner###WorldOutliner", left);
        ImGui::DockBuilderDockWindow(u8"\ue154 Details###Details", right);
        ImGui::DockBuilderDockWindow("Viewport", center);
        if (ImGuiDockNode* node = ImGui::DockBuilderGetNode(center)) node->LocalFlags |= ImGuiDockNodeFlags_NoTabBar;
        ImGui::DockBuilderDockWindow(u8"\ue0d7 Content Browser###ContentBrowser", bottom);
        ImGui::DockBuilderDockWindow(u8"\ue20a Build Log###BuildLog", bottom);
        ImGui::DockBuilderFinish(dockId);
    }
    if ((resetLayout_ || !ImGui::DockBuilderGetNode(dockId)) && (vp->WorkSize.x <= 0 || vp->WorkSize.y <= 0)) resetLayout_ = true;
    ImGui::DockSpaceOverViewport(dockId, vp);
    ImGuiWindowClass panelClass;
    panelClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoWindowMenuButton | ImGuiDockNodeFlags_NoCloseButton;
    ImGui::SetNextWindowClass(&panelClass);
    if (ImGui::Begin(u8"\ue106 World Outliner###WorldOutliner")) FEditorOutliner(*this).Draw();
    ImGui::End();
    viewportFocused_ = false;
    ImGui::SetNextWindowClass(&panelClass);
    if (ImGui::Begin("Viewport")) DrawViewport(); else { flying_ = false; viewportWidth_ = viewportHeight_ = 0; }
    ImGui::End();
    ImGui::SetNextWindowClass(&panelClass);
    if (focusContent) ImGui::SetNextWindowFocus();
    if (ImGui::Begin(u8"\ue0d7 Content Browser###ContentBrowser")) FEditorContentBrowser(*this).Draw();
    ImGui::End();
    if (shapePreviewTarget_)
    {
        const AActor* detailsActor = DetailsActor();
        if (!detailsActor || detailsActor->mesh != shapePreviewTarget_ || detailComp_ != DetailMesh)
            FinalizeShapePreview();
    }
    ImGui::SetNextWindowClass(&panelClass);
    if (ImGui::Begin(u8"\ue154 Details###Details")) FEditorDetailsPanel(*this).Draw();
    ImGui::End();
    if (shapePreviewTarget_ && !ImGui::IsAnyItemActive()) FinalizeShapePreview();
    if (showBuildLog_) FEditorBottomTabs(*this).Draw();
    if (showRenderSettings_) DrawRenderSettings();
    if (showDeveloperSettings_)
    {
        const auto description = DescribeDeveloperSettings(developerSettings_,
            ActiveWorld().GetScene().renderFeatures, worldRenderer_.Stats().activeRayBackend);
        if (DrawDeveloperSettingsPanel(showDeveloperSettings_, developerSettings_, description))
        {
            if (!developerOverride_.Apply(developerSettings_.legacyOverride))
                developerSettings_.legacyOverride = developerOverride_.ActiveOverride();
            developerSettings_.Save();
        }
    }
    if (showMatEditor_) DrawMaterialEditor();
    if (showProjectSettings_) DrawProjectSettings();
    if (showDemo_) ImGui::ShowDemoWindow(&showDemo_);
}



void EditorEngine::DrawRenderSettings()
{
    ImGui::SetNextWindowSize(ImVec2(400, 320), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Render Settings", &showRenderSettings_))
    {
        // Two independent profiles: the Editor tab drives the live viewport; the
        // Game tab is what a packaged/PIE build runs (persisted to GameSettings.ini).
        ImGui::TextUnformatted("Profile:");
        ImGui::SameLine(); if (ImGui::RadioButton("Editor", rsTab_ == 0)) rsTab_ = 0;
        ImGui::SameLine(); if (ImGui::RadioButton("Game",   rsTab_ == 1)) rsTab_ = 1;
        ImGui::Separator();

        // The Editor profile edits live; the Game profile is frozen mid-play.
        const bool disabled = (rsTab_ == 1) && playing_;
        if (disabled) ImGui::TextColored(ImVec4(0.88f, 0.66f, 0.35f, 1), "PIE running -- Game settings frozen");
        ImGui::BeginDisabled(disabled);

        const char* profile = (rsTab_ == 0) ? "Editor" : "Game";
        FRenderQuality rs = disabled ? gameRS_ : FRenderQualityCVars::Read(profile);
        bool changed = false;

        if (ImGui::CollapsingHeader("Rasterization", ImGuiTreeNodeFlags_DefaultOpen))
        {
            int aaIdx = (rs.ssaa >= 2) ? 1 : 0;
            const char* aaItems[] = { "Off (1x)", "SSAA 2x" };
            if (ImGui::Combo("Anti-Aliasing", &aaIdx, aaItems, 2)) { rs.ssaa = (aaIdx == 1) ? 2 : 1; changed = true; }
            changed |= ImGui::SliderFloat("Ambient Strength", &rs.ambientStrength, 0.0f, 3.0f);
            changed |= ImGui::SliderFloat("Exposure EV", &rs.exposureEV, -16.0f, 16.0f);
            changed |= ImGui::SliderFloat("Anisotropy", &rs.anisotropy, 1.0f, 16.0f, "%.0fx");
        }
        if (ImGui::CollapsingHeader("Ray Tracing", ImGuiTreeNodeFlags_DefaultOpen))
        {
            changed |= ImGui::SliderInt  ("GI Samples",        &rs.giSamples,   0, 32);
            changed |= ImGui::SliderInt  ("GI Bounces",        &rs.giBounces,   0, 4);
            changed |= ImGui::SliderFloat("GI Strength",       &rs.giStrength,  0.0f, 3.0f);
            changed |= ImGui::SliderFloat("Reflection Strength", &rs.reflStrength, 0.0f, 1.0f);
            changed |= ImGui::SliderFloat("Shininess",         &rs.shininess, 1.0f, 256.0f);
            changed |= ImGui::SliderInt  ("Shadow Samples",    &rs.shadowSamples, 1, 16);
            changed |= ImGui::SliderFloat("Shadow Softness",   &rs.shadowSoftness, 0.0f, 0.3f);
            changed |= ImGui::SliderInt  ("Temporal Frames",    &rs.temporalFrames, 1, 32);
        }

        ImGui::EndDisabled();
        if (changed) { FRenderQualityCVars::Write(profile, rs); SaveRenderSettings(); }       // persist immediately to ini
    }
    ImGui::End();
}

void EditorEngine::LoadRenderSettings()
{
    // EditorSettings.ini holds BOTH profiles ([Editor] drives the viewport,
    // [Game] mirrors GameSettings.ini for editing here). Legacy single-[Render]
    // files are still read as the Editor profile so old configs keep working.
    FIniFile ini;
    FRenderQuality editor{};
    FRenderQuality game{};
    if (ini.LoadFromFile("Config/EditorSettings.ini")) {
        editor = ReadRenderQuality(ini, "Editor", editor);
        editor = ReadRenderQuality(ini, "Render", editor);   // legacy fallback
        game = ReadRenderQuality(ini, "Game", game);
    }
    FRenderQualityCVars::Write("Editor", editor);
    FRenderQualityCVars::Write("Game", game);
    editorRS_ = editor;
    gameRS_ = game;
}

void EditorEngine::SaveRenderSettings()
{
    namespace fs = std::filesystem;
    std::error_code ec; fs::create_directories("Config", ec);
    // Both profiles live in the editor's own ini...
    {
        std::ofstream f("Config/EditorSettings.ini");
        if (f) {
            f << "# Editor render preferences (auto-saved). Two profiles:\n"
                 "# [Editor] = live viewport, [Game] = packaged/PIE build.\n";
            WriteRenderQuality(f, "Editor", FRenderQualityCVars::Read("Editor"));
            WriteRenderQuality(f, "Game", FRenderQualityCVars::Read("Game"));
        }
    }
    // ...and the Game profile is also written standalone for the shipped game.
    {
        std::ofstream f("Config/GameSettings.ini");
        if (f) {
            f << "# Game render settings consumed by the standalone build.\n";
            WriteRenderQuality(f, "Render", FRenderQualityCVars::Read("Game"));
        }
    }
}





void EditorEngine::NewMaterial()
{
    namespace fs = std::filesystem;
    std::error_code ec; fs::create_directories(contentDir_, ec);
    std::string path;
    for (int i = 1; i < 1000; ++i)
    {
        path = contentDir_ + "/Material_" + std::to_string(i) + ".material";
        if (!fs::exists(path, ec)) break;
    }
    Material m; m.kd = glm::vec3(0.7f); m.ks = glm::vec3(0.3f); m.shininess = 32.0f;
    UMaterial::Save(path, m);
    content_.clear(); ScanContent();
    matEditPath_ = path; showMatEditor_ = true;   // open the editor on the new material
}

std::string EditorEngine::SaveMaterialAsset(const std::string& path, const Material& m)
{
    namespace fs = std::filesystem;
    std::string target = path;
    std::string ext = fs::path(path).extension().string();
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    if (ext != ".material")                          // never overwrite a .mtl source
        target = fs::path(path).replace_extension(".material").string();
    UMaterial::Save(target, m);
    content_.clear(); ScanContent();
    return target;
}

void EditorEngine::ApplyMaterialToSelected(const std::string& path)
{
    if (playing_) return;
    auto& actors = ActiveWorld().GetScene().Actors;
    if (selected_ < 0 || selected_ >= (int)actors.size()) return;
    UMeshComponent* mc = actors[selected_]->mesh;
    if (!mc) return;
    PushUndo();
    mc->materialRef = path;
    mc->sharedMaterial = UMaterial::Resolve(path);
    mc->MarkRenderStateDirty();
}

// Shared kd/ks/shininess/mirror/texture widgets (Details + Material Editor).
// Returns true if any field changed this frame.


// Project Settings: choose the DefaultWorld loaded on editor startup (and by a
// packaged game). Persisted to Setting/DefaultEngine.ini [Startup] DefaultWorld,
// preserving all unrelated settings in the existing INI file.
void EditorEngine::DrawProjectSettings()
{
    namespace fs = std::filesystem;
    static char buf[128];
    static FRenderFeatures projectFeatures;
    static bool saveFailed = false;
    ImGui::SetNextWindowSize(ImVec2(560, 480), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Project Settings", &showProjectSettings_))
    {
        if (ImGui::IsWindowAppearing())
        {
            saveFailed = false;
            FIniFile ini; std::string def;
            if (ini.LoadFromFile("Setting/DefaultEngine.ini")) def = ini.GetString("Startup", "DefaultWorld", "");
            FProjectDescriptor descriptor;
            descriptor.LoadSettings("Setting/DefaultEngine.ini");
            projectFeatures = descriptor.defaultRenderFeatures;
            std::snprintf(buf, sizeof(buf), "%s", def.c_str());
        }
        ImGui::TextDisabled("DefaultWorld: loaded on editor startup (and by a packaged game).");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputText("##defworld", buf, sizeof(buf));
        if (ImGui::BeginCombo("Pick from Content", buf[0] ? buf : "(choose)"))
        {
            for (const FEditorContentAsset& e : content_)
                if (e.category == "World")
                { fs::path world = e.relativePath; world.replace_extension();
                  const std::string stem = world.generic_string();
                  if (ImGui::Selectable(stem.c_str())) std::snprintf(buf, sizeof(buf), "%s", stem.c_str()); }
            ImGui::EndCombo();
        }
        if (ImGui::SmallButton("Use Current World")) std::snprintf(buf, sizeof(buf), "%s", worldName_.c_str());
        ImGui::Separator();
        bool hardwareRaster = true;
        ImGui::BeginDisabled(); ImGui::Checkbox("Hardware Raster (required)", &hardwareRaster); ImGui::EndDisabled();
        ImGui::Checkbox("Ray Tracing", &projectFeatures.rayTracing);
        ImGui::BeginDisabled(!projectFeatures.rayTracing);
        ImGui::Checkbox("Ray-Traced Shadows", &projectFeatures.rayTracedShadows);
        ImGui::Checkbox("Ray-Traced GI", &projectFeatures.rayTracedGI);
        ImGui::Checkbox("Ray-Traced Reflections", &projectFeatures.rayTracedReflections);
        ImGui::Checkbox("Ray-Traced Translucency", &projectFeatures.rayTracedTranslucency);
        int backend = BackendIndex(projectFeatures.rayTracingBackend);
        if (ImGui::Combo("Ray Tracing Backend", &backend, kBackends, 3))
            projectFeatures.rayTracingBackend = BackendFromIndex(backend);
        ImGui::EndDisabled();
        ImGui::TextDisabled("Requested backend: %s",
            projectFeatures.rayTracing ? FProjectDescriptor::RayTracingBackendName(projectFeatures.rayTracingBackend) : "Off");
        ImGui::TextWrapped("Current viewport: %s", DescribeRayTracingStatus(
            ActiveWorld().GetScene().renderFeatures, worldRenderer_.Stats()).c_str());
        if (!worldRenderer_.Stats().backendReason.empty())
            ImGui::TextWrapped("Backend note: %s", worldRenderer_.Stats().backendReason.c_str());
        ImGui::Separator();
        if (ImGui::Button("Save"))
        {
            saveFailed = !FProjectDescriptor::SaveProjectSettings(
                "Setting/DefaultEngine.ini", buf, projectFeatures);
            if (!saveFailed)
            {
                proj_.defaultRenderFeatures = projectFeatures;
                proj_.startupWorld = buf;
                std::printf("[Editor] DefaultWorld = %s\n", buf);
            }
            else std::fprintf(stderr, "[Editor] Could not save Setting/DefaultEngine.ini\n");
        }
        ImGui::SameLine(); ImGui::TextDisabled("-> Setting/DefaultEngine.ini");
        if (saveFailed) ImGui::TextWrapped("Could not save project settings. Check the file and folder permissions.");
    }
    ImGui::End();
}

// Material editor window: edits the SHARED material asset (UMaterial::Resolve),
// so every object that references it updates live; Save writes the .material file.
void EditorEngine::DrawMaterialEditor()
{
    if (!showMatEditor_) return;
    ImGui::SetNextWindowSize(ImVec2(360, 320), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Material Editor", &showMatEditor_))
    {
        Material* m = matEditPath_.empty() ? nullptr : UMaterial::Resolve(matEditPath_);
        if (!m) ImGui::TextDisabled("Double-click a material in the Content Browser.");
        else
        {
            ImGui::TextDisabled("%s", matEditPath_.c_str());
            ImGui::TextColored(ImVec4(0.7f, 0.8f, 0.9f, 1), "Edits affect every object using this material.");
            ImGui::Separator();
            const bool ch = DrawMaterialFields(*m);
            ImGui::Separator();
            if (ImGui::Button("Save to .material")) matEditPath_ = SaveMaterialAsset(matEditPath_, *m);
            (void)ch; // shared renderer extracts live material values each frame
        }
    }
    ImGui::End();
}









void EditorEngine::SnapshotDetailsEditStart()
{
    // Snapshot at the same widget activation boundary as the inspector edits.
    if (ImGui::IsItemActivated()) PushUndo();
}



void EditorEngine::FinalizeShapePreview()
{
    if (!shapePreviewTarget_) return;
    shapePreviewTarget_->mesh = UMesh::Resolve(shapePreviewTarget_->meshRef);
    shapePreviewTarget_->MarkRenderStateDirty();
    shapePreviewTarget_ = nullptr;
}











void EditorEngine::RenderViewport(FSceneRenderer& renderer)
{
    if (viewportWidth_ <= 0 || viewportHeight_ <= 0) { viewportShown_ = false; return; }
    const int w = viewportWidth_, h = viewportHeight_;
    // Apply the editor fly-camera to the active world's camera for this render.
    UWorld& world = ActiveWorld();
    ACamera cam = world.GetCamera();
    if (!playing_)
    {
        cam.eye = camEye_;
        cam.SetOrientation(camYaw_, camPitch_);
    }
    cam.SetFOV(60.0f, (float)w / (float)h);
    world.GetCamera() = cam;

    if (viewportTarget_.Kind() != ERenderTargetKind::TextureViewport ||
        !viewportTarget_.Resize(w, h, ContextGeneration()))
        viewportTarget_ = FRenderTarget::TextureViewport(w, h, ContextGeneration());

    FRenderQuality frameQuality = activeRS();
    frameQuality.depthView = depthView_;
    const FRenderFeatures requestFeatures = ViewportRenderFeatures(world.GetScene().renderFeatures, world.GetScene().shadingModel);
    const FBackendSelection& backend =
        ResolveRayTracingBackend(requestFeatures.rayTracingBackend);
    const FDeveloperRenderFrame developerFrame{&world, &cam, &viewportTarget_,
        &requestFeatures, &frameQuality, &backend, ContextGeneration()};
    if (ImGui::GetCurrentContext() && ImGui::GetCurrentContext()->WithinFrameScope) ++viewportCallsInsideUI_;
    else ++viewportCallsOutsideUI_;
    viewportShown_ = developerOverride_.Render(developerFrame, [&] { return renderer.Render(
        world, cam, viewportTarget_, requestFeatures,
        frameQuality, backend, ContextGeneration()); });
    if (developerSettings_.legacyOverride != developerOverride_.ActiveOverride())
    {
        developerSettings_.legacyOverride = developerOverride_.ActiveOverride();
        developerSettings_.Save();
    }
    renderedCamera_ = cam;
    renderedWorld_ = &world;
}

void EditorEngine::DrawViewport()
{
    viewportFocused_ = ImGui::IsWindowFocused();
    const FRenderFeatures viewportFeatures = ViewportRenderFeatures(ActiveWorld().GetScene().renderFeatures, ActiveWorld().GetScene().shadingModel);
    DrawDeveloperLifecycleBadges(DescribeDeveloperSettings(developerSettings_,
        viewportFeatures, worldRenderer_.Stats().activeRayBackend));
    if (const auto* legacy = LegacyFeature(developerOverride_.ActiveOverride()))
        ImGui::TextDisabled("[%s] %s", legacy->displayName.c_str(), playing_ ? "Playing (PIE)" : "Editor World");
    else {
        const auto& stats = worldRenderer_.Stats();
        ImGui::TextDisabled("[%s] %s", DescribeRayTracingStatus(viewportFeatures, stats).c_str(),
                           playing_ ? "Playing (PIE)" : "Editor World");
        ImGui::TextWrapped("RT status: %s", stats.backendReason.empty()
            ? "Awaiting first rendered frame" : stats.backendReason.c_str());
    }
    ImGui::Separator();

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const int w = (int)avail.x, h = (int)avail.y;
    if (w <= 0 || h <= 0) { viewportWidth_ = viewportHeight_ = 0; flying_ = false; return; }

    viewportWidth_ = w; viewportHeight_ = h;
    UWorld& world = ActiveWorld();
    const ACamera& cam = renderedCamera_;
    const bool shown = viewportShown_ && renderedWorld_ == &world;
    if (shown) ImGui::Image((ImTextureID)(intptr_t)viewportTarget_.ColorTexture(), avail, ImVec2(0, 1), ImVec2(1, 0));
    else { flying_ = false; return; }

    // Content Browser -> viewport drops: a mesh spawns a new actor; a material is
    // applied to the actor under the cursor (ray-picked at the drop point).
    if (!playing_ && ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_MESH")) {
            std::string path; if (EditorLegacyPathFromUtf8((const char*)pl->Data, path)) ImportAsset(path);
        }
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_MAT"))
        { std::string path; if (EditorLegacyPathFromUtf8((const char*)pl->Data, path)) { PickActor(w, h); ApplyMaterialToSelected(path); } }
        ImGui::EndDragDropTarget();
    }

    if (shown)
    {
        // ---- transform gizmo (ImGuizmo) over the selected actor, editor only ----
        // ImGuizmo needs standard GL matrices, but the engine renders with the FCG
        // convention; we build a matching glm lookAt/perspective (same eye/fwd/up/
        // fov/aspect) purely to drive the gizmo overlay -- it lines up with the
        // rendered image in screen space. Edits decompose back into actor TRS.
        bool gizmoBusy = false;
        auto& actors = world.GetScene().Actors;
        if (!playing_ && selected_ >= 0 && selected_ < (int)actors.size())
        {
            ImGuizmo::SetOrthographic(false);
            ImGuizmo::AllowAxisFlip(false);   // keep axes fixed (no camera-facing flip)
            ImGuizmo::SetDrawlist();
            const ImVec2 rmin = ImGui::GetItemRectMin();
            ImGuizmo::SetRect(rmin.x, rmin.y, (float)w, (float)h);

            const glm::mat4 view = glm::lookAt(cam.eye, cam.eye - cam.w, cam.v);
            // Build the projection from the camera's actual frustum planes (l/r/b/t
            // at near distance d) -- matches the rendered image exactly and avoids
            // any radians/degrees ambiguity in glm::perspective.
            const glm::mat4 proj = glm::frustum(cam.l, cam.r, cam.b, cam.t, cam.d, 3000.0f);
            const ImGuizmo::OPERATION op = gizmoOp_ == 1 ? ImGuizmo::ROTATE
                                         : gizmoOp_ == 2 ? ImGuizmo::SCALE
                                                         : ImGuizmo::TRANSLATE;
            const ImGuizmo::MODE mode = gizmoLocal_ ? ImGuizmo::LOCAL : ImGuizmo::WORLD;

            AActor* a = actors[selected_];
            glm::mat4 model = a->RootComponent->GetWorldMatrix();
            const bool changed = ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(proj),
                                                      op, mode, glm::value_ptr(model));

            // Snapshot once at drag start: Manipulate only edits the local `model`
            // here -- the actor's TRS is still the pre-edit state until SetActor*
            // below -- so PushUndo() now captures the correct "before" world.
            const bool usingNow = ImGuizmo::IsUsing();
            if (usingNow && !gizmoWasUsing_) PushUndo();
            gizmoWasUsing_ = usingNow;

            if (changed)
            {
                // The gizmo edits the WORLD matrix; convert back to the parent's
                // local space so a parented actor's relative TRS stays correct.
                glm::mat4 local = model;
                if (a->RootComponent->attachParent)
                    local = glm::inverse(a->RootComponent->attachParent->GetWorldMatrix()) * model;
                glm::vec3 t, r, s;
                ImGuizmo::DecomposeMatrixToComponents(glm::value_ptr(local), &t.x, &r.x, &s.x);
                a->RootComponent->SetRelativeTransform(t, r, s);
            }
            gizmoBusy = ImGuizmo::IsOver() || ImGuizmo::IsUsing();
        }

        // Green collision wireframes over the viewport (box edges + sphere rings).
        { const ImVec2 rm = ImGui::GetItemRectMin(); DrawColliders(cam, rm.x, rm.y, w, h); }

        // Latch fly-mode while RMB is held (so hover flicker during a drag does
        // not interrupt simultaneous rotate + WASD movement).
        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            flying_ = true;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Right))
            flying_ = false;

        if (flying_ && !playing_)
            UpdateEditorCamera(w, h);
        else if (!playing_ && !gizmoBusy && ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            PickActor(w, h);

        // Mouse wheel over the viewport: dolly the camera along its forward axis
        // (zoom in/out). Shift = faster. -w is forward (ACamera convention).
        if (!playing_ && ImGui::IsItemHovered() && !flying_)
        {
            const float wheel = ImGui::GetIO().MouseWheel;
            if (wheel != 0.0f)
            {
                const float step = (ImGui::GetIO().KeyShift ? 4.0f : 1.2f) * wheel;
                camEye_ += (-cam.w) * step;
            }
        }
    }
}

void EditorEngine::UpdateEditorCamera(int /*w*/, int /*h*/)
{
    ImGuiIO& io = ImGui::GetIO();

    // RMB drag -> yaw/pitch (yaw matches cursor direction).
    camYaw_   += io.MouseDelta.x * 0.15f;
    camPitch_ -= io.MouseDelta.y * 0.15f;
    camPitch_  = (camPitch_ >  89.0f) ?  89.0f : (camPitch_ < -89.0f ? -89.0f : camPitch_);

    // WASD/QE fly along the current basis -- applied together with rotation.
    ACamera& cam = editorWorld_->GetCamera();
    cam.SetOrientation(camYaw_, camPitch_);
    const glm::vec3 fwd = -cam.w, right = cam.u, up = cam.v;
    const float speed = (io.KeyShift ? 14.0f : 5.0f) * io.DeltaTime;
    if (ImGui::IsKeyDown(ImGuiKey_W)) camEye_ += fwd   * speed;
    if (ImGui::IsKeyDown(ImGuiKey_S)) camEye_ -= fwd   * speed;
    if (ImGui::IsKeyDown(ImGuiKey_D)) camEye_ += right * speed;
    if (ImGui::IsKeyDown(ImGuiKey_A)) camEye_ -= right * speed;
    if (ImGui::IsKeyDown(ImGuiKey_E)) camEye_ += up    * speed;
    if (ImGui::IsKeyDown(ImGuiKey_Q)) camEye_ -= up    * speed;
}

void EditorEngine::PickActor(int w, int h)
{
    const ImVec2 mn = ImGui::GetItemRectMin();
    const ImVec2 mp = ImGui::GetIO().MousePos;
    const float fx = (mp.x - mn.x) / (float)w;          // 0..1 left->right
    const float fy = (mp.y - mn.y) / (float)h;          // 0..1 top->bottom
    const int px = (int)(fx * w);
    const int py = (int)((1.0f - fy) * h);              // FBO/ray origin = bottom-left

    const ACamera& cam = renderedCamera_;
    const URay ray = cam.generateRay(px, py, w, h);

    auto& actors = ActiveWorld().GetScene().Actors;
    float best = 1e30f; int bestIdx = -1;
    for (int i = 0; i < (int)actors.size(); ++i)
    {
        UMeshComponent* mc = actors[i]->mesh;
        if (!mc || !mc->mesh) continue;
        float t, u, v; int tri;
        if (mc->intersect(ray, t, tri, u, v) && t < best) { best = t; bestIdx = i; }
    }
    if (bestIdx >= 0) selected_ = bestIdx;
}

void EditorEngine::DrawColliders(const ACamera& cam, float imgX, float imgY, int w, int h)
{
    // Only the SELECTED actor's collider, and only while its Collision component
    // is the one selected in Details (Unreal-style: collision shown on select).
    auto& actors = ActiveWorld().GetScene().Actors;
    if (detailComp_ != DetailCollision || selected_ < 0 || selected_ >= (int)actors.size()) return;
    UShapeComponent* sel = actors[selected_]->physics;
    if (!sel) return;

    const glm::mat4 view = glm::lookAt(cam.eye, cam.eye - cam.w, cam.v);
    const glm::mat4 proj = glm::frustum(cam.l, cam.r, cam.b, cam.t, cam.d, 3000.0f);
    const glm::mat4 vp   = proj * view;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = IM_COL32(60, 230, 90, 255);            // Unreal-ish collision green

    auto project = [&](const glm::vec3& p, ImVec2& out) -> bool
    {
        glm::vec4 c = vp * glm::vec4(p, 1.0f);
        if (c.w <= 1e-4f) return false;                      // behind camera
        glm::vec3 ndc = glm::vec3(c) / c.w;
        out = ImVec2(imgX + (ndc.x * 0.5f + 0.5f) * w,
                     imgY + (1.0f - (ndc.y * 0.5f + 0.5f)) * h);
        return true;
    };
    auto line = [&](const glm::vec3& a3, const glm::vec3& b3)
    {
        ImVec2 pa, pb;
        if (project(a3, pa) && project(b3, pb)) dl->AddLine(pa, pb, col, 1.5f);
    };

    {
    UShapeComponent* p = sel;
        const glm::mat4& transform = p->GetWorldMatrix();

        if (p->GetShape() == EShape::Box)
        {
            const glm::vec3 he = static_cast<UBoxComponent*>(p)->halfExtents;
            glm::vec3 v[8];
            for (int i = 0; i < 8; ++i)
                v[i] = glm::vec3(transform * glm::vec4(glm::vec3((i & 1) ? he.x : -he.x,
                                     (i & 2) ? he.y : -he.y,
                                     (i & 4) ? he.z : -he.z), 1.f));
            const int edges[12][2] = {{0,1},{1,3},{3,2},{2,0}, {4,5},{5,7},{7,6},{6,4},
                                      {0,4},{1,5},{2,6},{3,7}};
            for (auto& e : edges) line(v[e[0]], v[e[1]]);
        }
        else if (p->GetShape() == EShape::Sphere)
        {
            const float r = static_cast<USphereComponent*>(p)->radius;
            const int N = 28;
            for (int ring = 0; ring < 3; ++ring)
                for (int i = 0; i < N; ++i)
                {
                    const float t0 = (float)i / N * 6.2831853f;
                    const float t1 = (float)(i + 1) / N * 6.2831853f;
                    glm::vec3 p0, p1;
                    if (ring == 0) { p0 = {std::cos(t0), std::sin(t0), 0}; p1 = {std::cos(t1), std::sin(t1), 0}; }
                    else if (ring == 1) { p0 = {std::cos(t0), 0, std::sin(t0)}; p1 = {std::cos(t1), 0, std::sin(t1)}; }
                    else { p0 = {0, std::cos(t0), std::sin(t0)}; p1 = {0, std::cos(t1), std::sin(t1)}; }
                    line(glm::vec3(transform * glm::vec4(p0 * r, 1.f)), glm::vec3(transform * glm::vec4(p1 * r, 1.f)));
                }
        }
    }
}

void EditorEngine::FocusActor(int idx)
{
    auto& actors = ActiveWorld().GetScene().Actors;
    if (idx < 0 || idx >= (int)actors.size()) return;
    AActor* a = actors[idx];
    selected_ = idx;

    glm::vec3 target = a->GetActorLocation();
    float dist = 6.0f;
    if (a->mesh && a->mesh->mesh && !a->mesh->mesh->vertices.empty())
    {
        glm::vec3 mn(1e30f), mx(-1e30f);
        for (const Vertex& v : a->mesh->mesh->vertices) { mn = glm::min(mn, v.position); mx = glm::max(mx, v.position); }
        const glm::vec3 s = a->GetActorScale();
        target = a->GetActorLocation() + (mn + mx) * 0.5f * s;          // mesh centroid (no rotation)
        const glm::vec3 ext = (mx - mn) * s;
        dist = glm::max(4.0f, glm::max(ext.x, glm::max(ext.y, ext.z)) * 1.6f);
    }

    // Forward from the current yaw/pitch (matches ACamera::SetOrientation).
    const float cy = std::cos(glm::radians(camYaw_)),  sy = std::sin(glm::radians(camYaw_));
    const float cp = std::cos(glm::radians(camPitch_)), sp = std::sin(glm::radians(camPitch_));
    const glm::vec3 fwd(sy * cp, sp, -cy * cp);
    camEye_ = target - fwd * dist;                                       // look at the actor
}

#endif // GAME_BUILD
