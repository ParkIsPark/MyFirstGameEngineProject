#include "EditorEngine.h"
#include "DeveloperSettingsPanel.h"
#include "TickableEditorObject.h"

#include <GL/glew.h>
#define GLFW_DLL
#include <GLFW/glfw3.h>

#include "imgui.h"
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
    delete editorWorld_;
}

// ---------------------------------------------------------------------------
void EditorEngine::SaveWorld()
{
    FinalizeShapePreview();
    const std::filesystem::path path = PrepareEditorWorldSavePath(contentDir_, worldName_);
    FWorldSerializer::SaveToFile(*editorWorld_, path.string().c_str());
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
    if (playing_) OnStop();                  // leave PIE before swapping worlds
    delete editorWorld_;
    editorWorld_ = w;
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
}

void EditorEngine::PushUndo()
{
    FinalizeShapePreview();
    if (!editorWorld_) return;
    undoStack_.push_back(CopyWorld(*editorWorld_));     // lossless in-memory snapshot
    if (undoStack_.size() > 64) { delete undoStack_.front(); undoStack_.erase(undoStack_.begin()); }
    for (UWorld* w : redoStack_) delete w;
    redoStack_.clear();                                 // a new edit forks the timeline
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

    ClearHistory();                          // a freshly opened world starts clean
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
    std::string ext = fs::path(path).extension().string();
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    const std::string stem = fs::path(path).stem().string();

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
    if (pieWorld_) { pieWorld_->EndPlay(); delete pieWorld_; pieWorld_ = nullptr; }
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
    for (const char* d : dirs)
    {
        std::error_code ec;
        if (!fs::is_directory(d, ec)) continue;
        contentDir_ = d;
        content_ = DiscoverEditorContent(d);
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

void EditorEngine::Render()
{
    if (!imguiReady_) return;
    DrawUI();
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
    DrawMenuBar();   // BeginMainMenuBar shrinks the viewport work area below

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

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 pos = vp->WorkPos, sz = vp->WorkSize;
    const float toolH = 40.0f, statusH = 24.0f, leftW = 230.0f, rightW = 300.0f, cbH = 168.0f;
    const ImGuiWindowFlags fixed = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus;

    ImGui::SetNextWindowPos(pos); ImGui::SetNextWindowSize(ImVec2(sz.x, toolH));
    if (ImGui::Begin("##Toolbar", nullptr, fixed | ImGuiWindowFlags_NoTitleBar)) DrawToolbar();
    ImGui::End();

    const float by = pos.y + toolH;
    const float bh = sz.y - toolH - statusH;
    const float centerW = sz.x - leftW - rightW;

    ImGui::SetNextWindowPos(ImVec2(pos.x, by)); ImGui::SetNextWindowSize(ImVec2(leftW, bh));
    if (ImGui::Begin("World Outliner", nullptr, fixed)) DrawOutliner();
    ImGui::End();

    ImGui::SetNextWindowPos(ImVec2(pos.x + leftW, by));
    ImGui::SetNextWindowSize(ImVec2(centerW, bh - cbH));
    viewportFocused_ = false;
    if (ImGui::Begin("Viewport", nullptr, fixed)) DrawViewport();
    else flying_ = false;
    ImGui::End();

    ImGui::SetNextWindowPos(ImVec2(pos.x + leftW, by + bh - cbH));
    ImGui::SetNextWindowSize(ImVec2(centerW, cbH));
    if (ImGui::Begin("Content Browser", nullptr, fixed)) DrawContentBrowser();
    ImGui::End();

    if (shapePreviewTarget_)
    {
        const auto& actors = editorWorld_->GetScene().Actors;
        if (selected_ < 0 || selected_ >= static_cast<int>(actors.size()) ||
            actors[selected_]->mesh != shapePreviewTarget_ || detailComp_ != DetailMesh)
            FinalizeShapePreview();
    }
    ImGui::SetNextWindowPos(ImVec2(pos.x + sz.x - rightW, by));
    ImGui::SetNextWindowSize(ImVec2(rightW, bh));
    if (ImGui::Begin("Details", nullptr, fixed)) DrawDetails();
    ImGui::End();
    if (shapePreviewTarget_ && !ImGui::IsAnyItemActive()) FinalizeShapePreview();

    DrawStatusBar(pos.x, by + bh, sz.x, statusH);

    if (showBuildLog_) DrawBuildLog();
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

void EditorEngine::DrawBuildLog()
{
    ImGui::SetNextWindowSize(ImVec2(620, 360), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Build Log", &showBuildLog_))
    {
        const char* status = buildMgr_.IsRunning() ? "Building..."
                           : buildMgr_.Done() ? (buildMgr_.Succeeded() ? "Succeeded" : "Failed")
                           : "Idle";
        const ImVec4 col = buildMgr_.IsRunning() ? ImVec4(0.88f, 0.78f, 0.25f, 1)
                         : (buildMgr_.Done() && buildMgr_.Succeeded()) ? ImVec4(0.30f, 0.78f, 0.42f, 1)
                         : (buildMgr_.Done()) ? ImVec4(0.90f, 0.35f, 0.30f, 1)
                                              : ImVec4(0.6f, 0.6f, 0.6f, 1);
        ImGui::TextColored(col, "Status: %s", status);
        ImGui::SameLine();
        ImGui::BeginDisabled(buildMgr_.IsRunning());
        if (ImGui::SmallButton("Rebuild Engine")) buildMgr_.Start("Engine.sln", "Debug", "Engine");
        ImGui::EndDisabled();
        ImGui::Separator();

        ImGui::BeginChild("##buildout", ImVec2(0, 0), true, ImGuiWindowFlags_HorizontalScrollbar);
        for (const std::string& line : buildMgr_.Snapshot())
            ImGui::TextUnformatted(line.c_str());
        if (buildMgr_.IsRunning() && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f)
            ImGui::SetScrollHereY(1.0f);     // autoscroll while building
        ImGui::EndChild();
    }
    ImGui::End();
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

void EditorEngine::DrawMenuBar()
{
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("File"))
    {
        if (ImGui::MenuItem("New World")) NewWorld();
        if (ImGui::MenuItem("Save World", "Ctrl+S")) SaveWorld();
        if (ImGui::BeginMenu("Open World"))
        {
            bool any = false;
            for (const FEditorContentAsset& e : content_)
                if (e.category == "World")
                { const std::string label = e.relativePath.generic_string();
                  any = true; if (ImGui::MenuItem(label.c_str())) LoadWorld(ResolveEditorContentPath(contentDir_, e).string()); }
            if (!any) ImGui::TextDisabled("(no .world in Content/)");
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Project Settings...")) showProjectSettings_ = true;
        if (ImGui::MenuItem("Developer Settings...")) showDeveloperSettings_ = true;
        ImGui::Separator();
        if (ImGui::MenuItem("Quit")) glfwSetWindowShouldClose(window_, GL_TRUE);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit"))
    {
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !undoStack_.empty())) Undo();
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !redoStack_.empty())) Redo();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Build"))
    {
        if (ImGui::MenuItem("Build Engine", nullptr, false, !buildMgr_.IsRunning()))
        { buildMgr_.Start("Engine.sln", "Debug", "Engine"); showBuildLog_ = true; }
        if (ImGui::MenuItem("Build Log", nullptr, showBuildLog_)) showBuildLog_ = !showBuildLog_;
        ImGui::EndMenu();
    }

    const char* title = "MyEngine Editor -- DefaultWorld.world";
    ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::CalcTextSize(title).x - 16);
    ImGui::TextDisabled("%s", title);
    ImGui::EndMainMenuBar();
}

void EditorEngine::DrawContentBrowser()
{
    namespace fs = std::filesystem;
    const char* tabs[] = { "All", "World", "Mesh", "Material", "Texture", "Script" };
    const int nTabs = (int)(sizeof(tabs) / sizeof(tabs[0]));
    for (int i = 0; i < nTabs; ++i) { if (i) ImGui::SameLine(); if (ImGui::RadioButton(tabs[i], cbFilter_ == i)) cbFilter_ = i; }
    ImGui::SameLine(); if (ImGui::SmallButton("Refresh"))   { content_.clear(); ScanContent(); }
    ImGui::SameLine(); bool importClicked = ImGui::SmallButton("Import...");
    ImGui::SameLine(); ImGui::TextDisabled("  %s/", contentDir_.c_str());
    ImGui::Separator();

    const float cell = 96.0f;
    const int cols = (int)(ImGui::GetContentRegionAvail().x / cell);
    int shown = 0;
    fs::path toDelete, renFrom, renTo;
    for (int i = 0; i < (int)content_.size(); ++i)
    {
        const FEditorContentAsset& e = content_[i];
        const std::string cat = e.category;
        const std::string name = e.relativePath.generic_string();
        if (cbFilter_ != 0 && cat != tabs[cbFilter_]) continue;
        if (shown % (cols < 1 ? 1 : cols) != 0) ImGui::SameLine();
        ImGui::PushID(i);
        ImGui::BeginGroup();
        ImGui::Button((e.icon + "##icon").c_str(), ImVec2(74, 52));

        // Mesh / Material / Texture / HDRI assets are drag sources -> drop onto a
        // slot. HDRI (.hdr) and Texture both drag as ASSET_TEX so an .hdr can be
        // dropped onto an Environment Light's Sky Image slot.
        if ((cat == "Mesh" || cat == "Material" || cat == "Texture" || cat == "HDRI" || cat == "Script") && ImGui::BeginDragDropSource(ImGuiDragDropFlags_None))
        {
            std::string full = ResolveEditorContentPath(contentDir_, e).string();
            const char* pl = cat == "Mesh" ? "ASSET_MESH" : cat == "Material" ? "ASSET_MAT" :
                cat == "Script" ? "ASSET_LUA" : "ASSET_TEX";
            ImGui::SetDragDropPayload(pl, full.c_str(), full.size() + 1);
            ImGui::Text("%s %s", e.icon.c_str(), name.c_str());
            ImGui::EndDragDropSource();
        }

        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            const std::string full = ResolveEditorContentPath(contentDir_, e).string();
            if      (cat == "World")    LoadWorld(full);
            else if (cat == "Mesh")     ImportAsset(full);
            else if (cat == "Material") { matEditPath_ = full; showMatEditor_ = true; }
            // HDRI: assign via an Environment Light's Sky Image slot (drag the .hdr there).
        }
        if (ImGui::BeginPopupContextItem("ctx"))
        {
            const std::string full = ResolveEditorContentPath(contentDir_, e).string();
            if (cat == "World"    && ImGui::MenuItem("Open"))          LoadWorld(full);
            if (cat == "Mesh"     && ImGui::MenuItem("Add to Scene"))  ImportAsset(full);
            if (cat == "Material" && ImGui::MenuItem("Edit Material")) { matEditPath_ = full; showMatEditor_ = true; }
            if (cat == "Material" && ImGui::MenuItem("Apply to Selected", nullptr, false, !playing_)) ApplyMaterialToSelected(full);
            if (cat == "HDRI") ImGui::TextDisabled("Drag onto an Env Light's Sky Image");
            if (cat == "Script") ImGui::TextDisabled("Drag onto a Script Component");
            if (ImGui::MenuItem("Rename")) { cbRename_ = i; std::snprintf(cbBuf_, sizeof(cbBuf_), "%s", e.relativePath.filename().string().c_str()); }
            if (ImGui::MenuItem("Delete")) toDelete = e.relativePath;
            ImGui::EndPopup();
        }

        if (cbRename_ == i)
        {
            ImGui::SetNextItemWidth(80);
            if (ImGui::InputText("##ren", cbBuf_, sizeof(cbBuf_), ImGuiInputTextFlags_EnterReturnsTrue))
            {
                const fs::path leaf(cbBuf_);
                if (!leaf.empty() && leaf == leaf.filename() && leaf != "." && leaf != "..")
                { renFrom = e.relativePath; renTo = e.relativePath.parent_path() / leaf; }
                cbRename_ = -1;
            }
            if (ImGui::IsItemDeactivated()) cbRename_ = -1;
        }
        else
        {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 80);
            ImGui::TextWrapped("%s", name.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndGroup();
        ImGui::PopID();
        ++shown;
    }
    if (shown == 0) ImGui::TextDisabled("(no assets in this filter)");

    if (ImGui::BeginPopupContextWindow("cbWin",
            ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
    {
        if (ImGui::MenuItem("New World"))         NewWorld();
        if (ImGui::MenuItem("New Material"))      NewMaterial();
        if (ImGui::MenuItem("Import OBJ/FBX...")) importClicked = true;
        if (ImGui::MenuItem("Refresh"))           { content_.clear(); ScanContent(); }
        ImGui::EndPopup();
    }

    // Native OS file picker (blocks until the user picks/cancels). Deferred to
    // here so it is never invoked while an ImGui popup is mid-frame.
    if (importClicked)
    {
        std::string p = FFileDialog::OpenAsset();
        if (!p.empty()) ImportAsset(p);
    }

    if (!toDelete.empty())
    {
        std::string error;
        DeleteEditorContentAsset(contentDir_, FEditorContentAsset{ toDelete, {}, {} }, error);
        content_.clear(); ScanContent();
    }
    if (!renFrom.empty() && !renTo.empty() && renFrom != renTo)
    {
        std::string error;
        RenameEditorContentAsset(contentDir_, FEditorContentAsset{ renFrom, {}, {} }, renTo.filename(), error);
        content_.clear(); ScanContent();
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
bool EditorEngine::DrawMaterialFields(Material& m, UMeshComponent* componentTarget)
{
    FEditorMaterialDraft edited = MakeEditorMaterialDraft(m);
    bool ch = false;
    bool reloadTexture = false;
    bool anyItemActive = false;
    auto track = [&](bool changed)
    {
        anyItemActive |= ImGui::IsItemActive();
        ch |= changed;
    };

    int blendMode = edited.blendMode == EMaterialBlendMode::Translucent ? 1 : 0;
    const char* blendModes[] = { "Opaque", "Translucent" };
    const bool blendChanged = ImGui::Combo("Blend Mode", &blendMode, blendModes, 2);
    track(blendChanged);
    if (blendChanged)
        edited.blendMode = blendMode == 1 ? EMaterialBlendMode::Translucent : EMaterialBlendMode::Opaque;

    ImGui::BeginDisabled(edited.blendMode != EMaterialBlendMode::Translucent);
    track(ImGui::SliderFloat("Opacity", &edited.opacity, 0.0f, 1.0f));
    track(ImGui::DragFloat("Refraction", &edited.refraction, 0.01f, 1.0f, 2.42f, "%.2f"));
    track(ImGui::ColorEdit3("Transmittance Color", &edited.transmittanceColor.x));
    track(ImGui::DragFloat("Transmittance Distance", &edited.transmittanceDistance,
                           0.05f, 0.0001f, 10000.0f, "%.3f"));
    track(ImGui::Checkbox("Cast Ray Traced Shadows", &edited.castRayTracedShadows));
    ImGui::EndDisabled();
    if (edited.blendMode == EMaterialBlendMode::Translucent)
    {
        const FRenderFeatures& features = ActiveWorld().GetScene().renderFeatures;
        const bool available = features.rayTracing && features.rayTracedTranslucency &&
            worldRenderer_.Stats().activeRayBackend != ERayTracingBackend::Auto;
        if (!available)
            ImGui::TextColored(ImVec4(0.88f, 0.66f, 0.35f, 1.0f),
                "Ray-traced translucency unavailable: using safe opaque/local fallback.");
    }

    track(ImGui::ColorEdit3("Diffuse",   &edited.kd.x));
    track(ImGui::ColorEdit3("Specular",  &edited.ks.x));
    track(ImGui::DragFloat ("Shininess", &edited.shininess, 1.0f, 0.0f, 256.0f));
    float mir = glm::max(edited.km.x, glm::max(edited.km.y, edited.km.z));
    const bool mirrorChanged = ImGui::SliderFloat("Legacy Mirror", &mir, 0.0f, 1.0f);
    track(mirrorChanged);
    if (mirrorChanged) edited.km = glm::vec3(mir);
    ImGui::TextDisabled("Legacy control; future PBR migration uses Metallic/Roughness.");

    const std::string tex = edited.diffuseTexPath.empty() ? "(none)" : edited.diffuseTexPath;
    ImGui::Text("Texture: %s", tex.c_str());
    ImGui::Button("Set Diffuse Texture  (drop image / click)", ImVec2(-1, 0));
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_TEX"))
        { edited.diffuseTexPath = CopyToContent(std::string((const char*)pl->Data)); reloadTexture = true; content_.clear(); ScanContent(); ch = true; }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::IsItemClicked())
    {
        std::string p = FFileDialog::OpenAsset();
        if (!p.empty()) { edited.diffuseTexPath = CopyToContent(p); reloadTexture = true; content_.clear(); ScanContent(); ch = true; }
    }
    if (!edited.diffuseTexPath.empty() && ImGui::SmallButton("Clear Texture"))
    { edited.diffuseTexPath.clear(); reloadTexture = true; ch = true; }

    if (componentTarget && activeMaterialUndoTarget_ != componentTarget)
    {
        activeMaterialUndoTarget_ = componentTarget;
        materialUndoCaptured_ = false;
    }
    if (ch)
    {
        auto captureUndo = [&]
        {
            if (!materialUndoCaptured_)
            {
                PushUndo();
                materialUndoCaptured_ = true;
            }
        };
        if (componentTarget) {
            CommitEditorComponentMaterialEdit(*componentTarget, edited, reloadTexture, captureUndo);
        } else
            CommitEditorMaterialEdit(m, edited, reloadTexture, {});
    }
    if (componentTarget && !anyItemActive)
    {
        activeMaterialUndoTarget_ = nullptr;
        materialUndoCaptured_ = false;
    }
    return ch;
}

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

void EditorEngine::DrawStatusBar(float x, float y, float w, float h)
{
    const ImGuiWindowFlags f = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::SetNextWindowPos(ImVec2(x, y)); ImGui::SetNextWindowSize(ImVec2(w, h));
    if (ImGui::Begin("##StatusBar", nullptr, f))
    {
        ImGui::TextColored(playing_ ? ImVec4(0.88f, 0.55f, 0.20f, 1) : ImVec4(0.30f, 0.78f, 0.42f, 1),
                           playing_ ? "Play-In-Editor" : "Editor Mode");
        ImGui::SameLine(); ImGui::TextDisabled("|  Selected: %s",
            (selected_ >= 0 && selected_ < (int)actorNames_.size()) ? actorNames_[selected_].c_str() : "(none)");
        const FRenderFeatures& features = ActiveWorld().GetScene().renderFeatures;
        if (const auto* legacy = LegacyFeature(developerOverride_.ActiveOverride()))
        {
            ImGui::SameLine(); ImGui::TextDisabled("|  %s (Deprecated)", legacy->displayName.c_str());
        }
        else {
        ImGui::SameLine(); ImGui::TextDisabled("|  %s",
            DescribeRayTracingStatus(features, worldRenderer_.Stats()).c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", worldRenderer_.Stats().backendReason.c_str());
        }
        ImGui::SameLine(ImGui::GetWindowWidth() - 150);
        ImGui::TextDisabled("%.0f FPS", ImGui::GetIO().Framerate);
    }
    ImGui::End();
}

void EditorEngine::DrawToolbar()
{
    if (!playing_) { if (ImGui::Button("|>  Play")) OnPlay(); }
    else {
        if (ImGui::Button("[]  Stop")) OnStop();
        if (playing_ && pieWorld_) {
            ImGui::SameLine();
            if (ImGui::Button(pieWorld_->IsPaused() ? "Resume" : "Pause")) pieWorld_->SetPaused(!pieWorld_->IsPaused());
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(playing_);
    if (ImGui::Button(">>  Play (Window)")) LaunchGameProcess();   // separate process
    ImGui::EndDisabled();

    // Undo / Redo (editor only; disabled when the stack is empty).
    ImGui::SameLine(0, 16);
    ImGui::BeginDisabled(playing_ || undoStack_.empty());
    if (ImGui::Button("Undo")) Undo();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(playing_ || redoStack_.empty());
    if (ImGui::Button("Redo")) Redo();
    ImGui::EndDisabled();

    FRenderFeatures& features = ActiveWorld().GetScene().renderFeatures;
    features.hardwareRaster = true;
    ImGui::SameLine(0, 16);
    bool hardwareRaster = true;
    ImGui::BeginDisabled(); ImGui::Checkbox("Hardware Raster", &hardwareRaster); ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::Checkbox("Ray Tracing", &features.rayTracing);
    ImGui::SameLine();
    ImGui::BeginDisabled(!features.rayTracing);
    ImGui::Checkbox("Shadows", &features.rayTracedShadows); ImGui::SameLine();
    ImGui::Checkbox("GI", &features.rayTracedGI); ImGui::SameLine();
    ImGui::Checkbox("Reflections", &features.rayTracedReflections); ImGui::SameLine();
    ImGui::Checkbox("Ray-Traced Translucency", &features.rayTracedTranslucency);
    ImGui::SameLine();
    int backend = BackendIndex(features.rayTracingBackend);
    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::Combo("##RTBackend", &backend, kBackends, 3)) features.rayTracingBackend = BackendFromIndex(backend);
    ImGui::EndDisabled();

    // Shading model (HW6 Q1-Q3) drives the CPU raster preview (editor + PIE raster).
    ImGui::SameLine(0, 16);
    ImGui::TextDisabled("Shading"); ImGui::SameLine();
    int& sm = ActiveWorld().GetScene().shadingModel;     // 0=Flat 1=Gouraud 2=Phong
    for (int i = 0; i < 3; ++i) { if (i) ImGui::SameLine(); if (ImGui::RadioButton(kShading[i], sm == i)) sm = i; }
    ImGui::SameLine(0, 12); ImGui::Checkbox("Depth", &depthView_);

    // Transform gizmo op + space (ImGuizmo, editor only).
    ImGui::SameLine(0, 16);
    ImGui::TextDisabled("Gizmo"); ImGui::SameLine();
    const char* gops[] = { "Move", "Rotate", "Scale" };
    for (int i = 0; i < 3; ++i) { if (i) ImGui::SameLine(); if (ImGui::RadioButton(gops[i], gizmoOp_ == i)) gizmoOp_ = i; }
    ImGui::SameLine(0, 8); ImGui::Checkbox("Local", &gizmoLocal_);

    ImGui::SameLine(0, 16);
    if (ImGui::Button("Render Settings")) showRenderSettings_ = true;

    const float fps = ImGui::GetIO().Framerate;
    ImGui::SameLine(ImGui::GetWindowWidth() - 210);
    ImGui::Text("FPS %.0f  (%.2f ms)", fps, 1000.0f / fps);
    ImGui::SameLine(); ImGui::Checkbox("Demo", &showDemo_);
}

void EditorEngine::DrawOutliner()
{
    auto& actors = ActiveWorld().GetScene().Actors;

    ImGui::BeginDisabled(playing_);                 // structure edits are editor-only
    if (ImGui::Button("+ Add Actor")) ImGui::OpenPopup("AddActorMenu");
    if (ImGui::BeginPopup("AddActorMenu"))
    {
        if (ImGui::MenuItem("Empty Actor")) AddActor("Empty",   "Actor");
        if (ImGui::MenuItem("Cube"))        AddActor("Cube",    "Cube");
        if (ImGui::MenuItem("Sphere"))      AddActor("Sphere",  "Sphere");
        if (ImGui::MenuItem("Plane"))       AddActor("Plane",   "Plane");
        if (ImGui::MenuItem("Point Light")) AddActor("Light",   "PointLight");
        if (ImGui::MenuItem("Env Light"))   AddActor("EnvLight","EnvLight");
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::TextDisabled("%d actors", (int)actors.size());
    ImGui::Separator();

    // Index of an actor in the parallel actors/actorNames_ arrays.
    auto indexOf = [&](AActor* a) -> int {
        for (int i = 0; i < (int)actors.size(); ++i) if (actors[i] == a) return i;
        return -1;
    };

    int toDelete = -1;
    AActor* reparentChild = nullptr; AActor* reparentParent = nullptr; bool doReparent = false;

    // Recursive node draw: an actor's children are the actors whose root component
    // is attached under this actor's root (the scene graph drives the tree). Tree
    // nodes give free collapse/expand; moving a parent moves children via the
    // attach chain.
    std::function<void(AActor*)> drawNode = [&](AActor* a)
    {
        const int i = indexOf(a);
        if (i < 0) return;
        std::vector<AActor*> kids;
        for (AActor* o : actors)
            if (o != a && o->RootComponent->attachParent && o->RootComponent->attachParent->GetOwner() == a) kids.push_back(o);

        const char* icon = a->mesh ? "[M]" : (dynamic_cast<ALight*>(a) ? "[L]" : "[*]");
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth
                                 | ImGuiTreeNodeFlags_DefaultOpen;
        if (selected_ == i) flags |= ImGuiTreeNodeFlags_Selected;
        if (kids.empty())   flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;

        char label[160];
        std::snprintf(label, sizeof(label), "%s %s##act%d", icon, actorNames_[i].c_str(), i);
        const bool open = ImGui::TreeNodeEx(label, flags);
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) selected_ = i;
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            FocusActor(i);                       // double-click -> fly camera to it

        // Drag an actor onto another to parent it; the payload carries the pointer.
        if (!playing_ && ImGui::BeginDragDropSource(ImGuiDragDropFlags_None))
        {
            ImGui::SetDragDropPayload("OUTLINER_ACTOR", &a, sizeof(AActor*));
            ImGui::Text("%s", actorNames_[i].c_str());
            ImGui::EndDragDropSource();
        }
        if (!playing_ && ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("OUTLINER_ACTOR"))
            { reparentChild = *(AActor**)pl->Data; reparentParent = a; doReparent = true; }
            ImGui::EndDragDropTarget();
        }

        if (!playing_ && ImGui::BeginPopupContextItem())
        {
            selected_ = i;
            if (ImGui::IsWindowAppearing())
                std::snprintf(cbBuf_, sizeof(cbBuf_), "%s", actorNames_[i].c_str());
            if (ImGui::InputText("Name", cbBuf_, sizeof(cbBuf_), ImGuiInputTextFlags_EnterReturnsTrue))
            { PushUndo(); actorNames_[i] = cbBuf_; actors[i]->name = cbBuf_; ImGui::CloseCurrentPopup(); }
            ImGui::Separator();
            if (a->RootComponent->attachParent && ImGui::MenuItem("Unparent"))
            { reparentChild = a; reparentParent = nullptr; doReparent = true; }
            if (ImGui::MenuItem("Delete")) toDelete = i;
            ImGui::EndPopup();
        }

        if (open && !kids.empty())
        {
            for (AActor* k : kids) drawNode(k);
            ImGui::TreePop();
        }
    };

    for (AActor* a : actors)
        if (a && a->RootComponent->attachParent == nullptr) drawNode(a);

    // Empty area below the tree = drop target to unparent (detach to world root).
    ImGui::Dummy(ImVec2(-1.0f, std::max(20.0f, ImGui::GetContentRegionAvail().y)));
    if (!playing_ && ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("OUTLINER_ACTOR"))
        { reparentChild = *(AActor**)pl->Data; reparentParent = nullptr; doReparent = true; }
        ImGui::EndDragDropTarget();
    }

    if (doReparent && reparentChild)               // deferred: applied after the tree
        SetActorParent(reparentChild, reparentParent);

    if (toDelete >= 0)                              // deferred: never mutate mid-iteration
        DeleteActorAt(toDelete);
}

void EditorEngine::DrawDetails()
{
    auto& actors = ActiveWorld().GetScene().Actors;
    if (selected_ < 0 || selected_ >= (int)actors.size())
    { ImGui::TextDisabled("Select an actor in the World Outliner."); return; }

    AActor* a = actors[selected_];
    UMeshComponent*      mc    = a->mesh;
    UShapeComponent* phys  = a->physics;
    ALight*              light = dynamic_cast<ALight*>(a);

    ImGui::Text("%s", actorNames_[selected_].c_str());
    if (playing_) { ImGui::SameLine(); ImGui::TextColored(ImVec4(0.88f, 0.66f, 0.35f, 1), "(PIE read-only)"); }
    ImGui::Separator();

    // ---- Component selector: click a component to inspect it ----
    ImGui::TextDisabled("Components");
    if (ImGui::Selectable("Actor (Root)", detailComp_ == DetailActor)) detailComp_ = DetailActor;
    if (mc    && ImGui::Selectable("Mesh Component", detailComp_ == DetailMesh)) detailComp_ = DetailMesh;
    if (phys)
    {
        const char* cs = phys->GetShape() == EShape::Sphere ? "Collision (Sphere)"
                       : phys->GetShape() == EShape::Box    ? "Collision (Box)" : "Collision";
        if (ImGui::Selectable(cs, detailComp_ == DetailCollision)) detailComp_ = DetailCollision;
    }
    if (light && light->lightComp && ImGui::Selectable("Light Component", detailComp_ == DetailLight)) detailComp_ = DetailLight;
    for (size_t componentIndex = 0; componentIndex < a->Components().size(); ++componentIndex)
    {
        auto* script = dynamic_cast<UScriptComponent*>(a->Components()[componentIndex].get());
        if (!script) continue;
        const std::string path = script->ScriptPath().empty() ? "Unassigned" : script->ScriptPath().generic_string();
        const std::string label = "Script [" + std::to_string(componentIndex) + "] -- " + path;
        ImGui::PushID(static_cast<int>(componentIndex));
        if (ImGui::Selectable(label.c_str(), detailComp_ == static_cast<int>(DetailScriptBase + componentIndex)))
        {
            detailComp_ = static_cast<int>(DetailScriptBase + componentIndex);
            scriptValidation_.clear();
        }
        ImGui::PopID();
    }
    UScriptComponent* selectedScript = detailComp_ >= DetailScriptBase
        ? ScriptComponentAt(*a, static_cast<size_t>(detailComp_ - DetailScriptBase)) : nullptr;
    // fall back to Root if the selected component does not exist on this actor
    if ((detailComp_ == DetailMesh && !mc) || (detailComp_ == DetailCollision && !phys) ||
        (detailComp_ == DetailLight && !(light && light->lightComp)) || (detailComp_ >= DetailScriptBase && !selectedScript))
        detailComp_ = DetailActor;
    ImGui::Separator();

    ImGui::BeginDisabled(playing_);
    if (detailComp_ == DetailActor)
        DrawActorTransformDetails(*a);
    else if (detailComp_ == DetailMesh && mc)
        DrawMeshDetails(*mc);
    else if (detailComp_ == DetailCollision && phys)
        DrawCollisionDetails(*phys);
    else if (detailComp_ == DetailLight && light && light->lightComp)
        DrawLightDetails(*light);
    else if (selectedScript)
        DrawScriptDetails(*a, *selectedScript);

    DrawAddComponentDetails(*a);
    ImGui::EndDisabled();
}

void EditorEngine::SnapshotDetailsEditStart()
{
    // Snapshot at the same widget activation boundary as the inspector edits.
    if (ImGui::IsItemActivated()) PushUndo();
}

void EditorEngine::DrawActorTransformDetails(AActor& actor)
{
    ImGui::SeparatorText(actor.RootComponent->attachParent ? "Transform (Actor, local)" : "Transform (Actor)");
    glm::vec3 loc = actor.RootComponent->relLocation;   // relative to parent (== world if unparented)
    if (ImGui::DragFloat3("Position", &loc.x, 0.05f))               actor.SetActorLocation(loc);
    SnapshotDetailsEditStart();
    glm::vec3 rot = actor.GetActorRotation();
    if (ImGui::DragFloat3("Rotation", &rot.x, 1.0f))                actor.SetActorRotation(rot);
    SnapshotDetailsEditStart();
    glm::vec3 scl = actor.GetActorScale();
    if (ImGui::DragFloat3("Scale",    &scl.x, 0.05f, 0.01f, 100.0f)) actor.SetActorScale(scl);
    SnapshotDetailsEditStart();
}

void EditorEngine::FinalizeShapePreview()
{
    if (!shapePreviewTarget_) return;
    shapePreviewTarget_->mesh = UMesh::Resolve(shapePreviewTarget_->meshRef);
    shapePreviewTarget_->MarkRenderStateDirty();
    shapePreviewTarget_ = nullptr;
}

void EditorEngine::DrawMeshDetails(UMeshComponent& mc)
{
    ImGui::SeparatorText("Mesh Component");
    const std::string ref = mc.meshRef.empty()
        ? (mc.mesh ? "(in-memory mesh)" : "(none)") : mc.meshRef;
    ImGui::Text("Mesh: %s", ref.c_str());
    if (mc.mesh) ImGui::Text("Triangles: %d", mc.mesh->triangleCount());

    {
        std::istringstream iss(mc.meshRef);
        std::string kind; iss >> kind;
        float r = 1.0f; int sw = 28, sh = 14;
        glm::vec3 cube(1.0f); glm::vec2 plane(5.0f);
        if (mc.meshRef == "/Engine/BasicShapes/Sphere.mesh") kind = "Sphere";
        else if (mc.meshRef == "/Engine/BasicShapes/Cube.mesh") kind = "Cube";
        else if (mc.meshRef == "/Engine/BasicShapes/Plane.mesh") kind = "Plane";
        else if (kind == "Sphere") iss >> r >> sw >> sh;
        else if (kind == "Cube") iss >> cube.x >> cube.y >> cube.z;
        else if (kind == "Plane") iss >> plane.x >> plane.y;

        if (kind == "Sphere" || kind == "Cube" || kind == "Plane")
        {
            ImGui::SeparatorText("Shape parameters");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Changes the shared mesh for this shape value.");
            bool changed = false, finished = false;
            auto track = [&](bool value) {
                changed |= value;
                if (ImGui::IsItemActivated()) PushUndo();
                finished |= ImGui::IsItemDeactivatedAfterEdit();
            };
            if (kind == "Sphere")
            {
                track(ImGui::SliderInt("Segments W", &sw, 3, 128));
                track(ImGui::SliderInt("Segments H", &sh, 2, 128));
                track(ImGui::DragFloat("Mesh Radius", &r, 0.02f, 0.05f, 100.0f));
            }
            else if (kind == "Cube") track(ImGui::DragFloat3("Half extents", &cube.x, 0.02f, 0.05f, 100.0f));
            else track(ImGui::DragFloat2("Mesh size", &plane.x, 0.02f, 0.05f, 100.0f));

            if (changed)
            {
                char buf[128];
                if (kind == "Sphere") std::snprintf(buf, sizeof(buf), "Sphere %g %d %d", r, sw, sh);
                else if (kind == "Cube") std::snprintf(buf, sizeof(buf), "Cube %g %g %g", cube.x, cube.y, cube.z);
                else std::snprintf(buf, sizeof(buf), "Plane %g %g", plane.x, plane.y);
                mc.meshRef = buf;
                if (kind == "Sphere" && r == 1.0f && sw == 28 && sh == 14) mc.meshRef = "/Engine/BasicShapes/Sphere.mesh";
                else if (kind == "Cube" && cube == glm::vec3(1.0f)) mc.meshRef = "/Engine/BasicShapes/Cube.mesh";
                else if (kind == "Plane" && plane == glm::vec2(5.0f)) mc.meshRef = "/Engine/BasicShapes/Plane.mesh";
                if (shapePreviewTarget_ && shapePreviewTarget_ != &mc) FinalizeShapePreview();
                if (!shapePreview_) shapePreview_ = std::make_unique<UMesh>();
                std::unique_ptr<UMesh> generated(kind == "Sphere" ? UMesh::GenerateSphere(r, sw, sh) :
                    kind == "Cube" ? UMesh::GenerateCube(cube) : UMesh::GeneratePlane(plane));
                shapePreview_->vertices = std::move(generated->vertices);
                shapePreview_->indices = std::move(generated->indices);
                shapePreview_->FinalizeGeometry();
                shapePreviewTarget_ = &mc;
                mc.mesh = shapePreview_.get();
                mc.MarkRenderStateDirty();
            }
            if (finished) FinalizeShapePreview();
        }
    }

    ImGui::SeparatorText("Component transform");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Changes only this actor's placement.");
    glm::vec3 mloc = mc.relLocation;
    if (ImGui::DragFloat3("Position", &mloc.x, 0.05f)) { mc.SetRelativeLocation(mloc); }
    SnapshotDetailsEditStart();
    glm::vec3 mrot = mc.relRotation;
    if (ImGui::DragFloat3("Rotation", &mrot.x, 1.0f))  { mc.SetRelativeRotation(mrot); }
    SnapshotDetailsEditStart();
    glm::vec3 mscl = mc.relScale;
    if (ImGui::DragFloat3("Scale",    &mscl.x, 0.05f, 0.01f, 100.0f)) { mc.SetRelativeScale(mscl); }
    SnapshotDetailsEditStart();

    ImGui::Button(mc.mesh ? "Replace Mesh  (drop asset / click)"
                           : "Assign Mesh  (drop asset / click)", ImVec2(-1, 0));
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_MESH"))
        {
            std::string p = CopyToContent(std::string((const char*)pl->Data));
            if (UMesh* nm = LoadMeshFile(p))
            { PushUndo(); mc.mesh = nm; mc.meshRef = p; mc.MarkRenderStateDirty(); content_.clear(); ScanContent(); }
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::IsItemClicked())
    {
        std::string p = FFileDialog::OpenAsset();
        if (!p.empty())
        {
            p = CopyToContent(p);
            if (UMesh* nm = LoadMeshFile(p))
            { PushUndo(); mc.mesh = nm; mc.meshRef = p; mc.MarkRenderStateDirty(); content_.clear(); ScanContent(); }
        }
    }
    if (mc.mesh)
    {
        // ---- Shared Material ASSET slot (Content/*.material) ----
        ImGui::SeparatorText("Material");
        ImGui::Text("Asset: %s", mc.materialRef.empty() ? "(none -- using override/mesh)" : mc.materialRef.c_str());
        ImGui::Button(mc.materialRef.empty() ? "Assign Material  (drop / pick)"
                                              : "Change Material  (drop / pick)", ImVec2(-1, 0));
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_MAT"))
            { PushUndo(); mc.materialRef = std::string((const char*)pl->Data);
              mc.sharedMaterial = UMaterial::Resolve(mc.materialRef); mc.MarkRenderStateDirty(); }
            ImGui::EndDragDropTarget();
        }
        if (ImGui::IsItemClicked()) ImGui::OpenPopup("PickMat");
        if (ImGui::BeginPopup("PickMat"))
        {
            bool any = false;
            for (const FEditorContentAsset& e : content_)
                if (e.category == "Material")
                { const std::string label = e.relativePath.generic_string();
                  any = true; if (ImGui::MenuItem(label.c_str()))
                    { PushUndo(); mc.materialRef = ResolveEditorContentPath(contentDir_, e).string();
                      mc.sharedMaterial = UMaterial::Resolve(mc.materialRef); mc.MarkRenderStateDirty(); } }
            if (!any) ImGui::TextDisabled("(no .material in Content/)");
            ImGui::EndPopup();
        }
        if (!mc.materialRef.empty())
        {
            ImGui::SameLine(); if (ImGui::SmallButton("Edit")) { matEditPath_ = mc.materialRef; showMatEditor_ = true; }
            ImGui::SameLine(); if (ImGui::SmallButton("Clear"))
            { PushUndo(); mc.materialRef.clear(); mc.sharedMaterial = nullptr; mc.MarkRenderStateDirty(); }
        }

        // Per-instance texture repeat (this object only, not the shared material).
        glm::vec2 tiling = mc.uvTiling;
        if (ImGui::DragFloat2("Texture Tiling", &tiling.x, 0.05f, 0.01f, 256.0f))
        { mc.uvTiling = tiling; mc.MarkRenderStateDirty(); }
        SnapshotDetailsEditStart();
        ImGui::Separator();

        if (mc.sharedMaterial)   // editing the shared asset -> affects every user
        {
            ImGui::TextColored(ImVec4(0.7f, 0.8f, 0.9f, 1), "Shared asset -- edits affect all users.");
            DrawMaterialFields(*mc.sharedMaterial);
            if (ImGui::Button("Save to .material"))
            { mc.materialRef = SaveMaterialAsset(mc.materialRef, *mc.sharedMaterial);
              mc.sharedMaterial = UMaterial::Resolve(mc.materialRef); mc.MarkRenderStateDirty(); }
        }
        else                      // per-instance override (or the mesh's own default)
        {
            Material& displayed = mc.hasMaterialOverride ? mc.materialOverride : mc.mesh->material;
            DrawMaterialFields(displayed, &mc);
        }
    }
}

void EditorEngine::DrawCollisionDetails(UShapeComponent& phys)
{
    ImGui::SeparatorText("Collision Transform");
    glm::vec3 off = phys.relLocation;
    if (ImGui::DragFloat3("Position", &off.x, 0.05f)) phys.SetRelativeLocation(off);
    SnapshotDetailsEditStart();
    glm::vec3 rot = phys.relRotation;
    if (ImGui::DragFloat3("Rotation", &rot.x, 1.f)) phys.SetRelativeRotation(rot);
    SnapshotDetailsEditStart();
    glm::vec3 scale = phys.relScale;
    if (ImGui::DragFloat3("Scale", &scale.x, 0.05f, 0.01f, 1000.f)) phys.SetRelativeScale(scale);
    SnapshotDetailsEditStart();
    if (phys.GetShape() == EShape::Sphere)
    { ImGui::DragFloat ("Radius (size)", &static_cast<USphereComponent*>(&phys)->radius, 0.05f, 0.01f, 1000.0f); SnapshotDetailsEditStart(); }
    else if (phys.GetShape() == EShape::Box)
    { ImGui::DragFloat3("Half Extents (size)", &static_cast<UBoxComponent*>(&phys)->halfExtents.x, 0.05f, 0.01f, 1000.0f); SnapshotDetailsEditStart(); }

    ImGui::SeparatorText("Rigid Body");
    bool simulate = phys.bSimulate;
    if (ImGui::Checkbox("Simulate Physics", &simulate))
    { PushUndo(); phys.bSimulate = simulate; }
    ImGui::SameLine(); ImGui::TextDisabled(phys.IsStatic() ? "(static)" : "(dynamic)");
    ImGui::BeginDisabled(!phys.bSimulate);
    ImGui::DragFloat("Mass",        &phys.mass,        0.1f,  0.0f, 100.0f); SnapshotDetailsEditStart();
    ImGui::DragFloat("Restitution", &phys.restitution, 0.01f, 0.0f, 1.0f);  SnapshotDetailsEditStart();
    ImGui::DragFloat("Friction",    &phys.friction,    0.01f, 0.0f, 1.0f);  SnapshotDetailsEditStart();
    bool affectedByGravity = phys.bAffectedByGravity;
    if (ImGui::Checkbox("Affected by Gravity", &affectedByGravity))
    { PushUndo(); phys.bAffectedByGravity = affectedByGravity; }
    ImGui::EndDisabled();
}

void EditorEngine::DrawLightDetails(ALight& light)
{
    LightComponent* lc = light.lightComp;
    if (dynamic_cast<EnvironmentLightComponent*>(lc)) ImGui::SeparatorText("Environment Light (GI)");
    else                                              ImGui::SeparatorText("Point Light");
    ImGui::ColorEdit3("Light Color", &lc->LightColor.x);                       SnapshotDetailsEditStart();
    ImGui::DragFloat3("Intensity",   &lc->LightIntensity.x, 0.05f, 0.0f, 50.0f); SnapshotDetailsEditStart();

    if (auto* el = dynamic_cast<EnvironmentLightComponent*>(lc))
    {
        // Sky image (HDRI / image): an actor-placed sky texture. Dropping or
        // picking copies it into Content/ so it serializes with the world and
        // is restored on reload. When set, it overrides the gradient + the
        // global sky in every render mode.
        ImGui::SeparatorText("Sky Image (HDRI)");
        ImGui::Text("Image: %s", el->skyTexPath.empty() ? "(none -- gradient)" : el->skyTexPath.c_str());
        ImGui::Button("Set Sky Image  (drop image / click)", ImVec2(-1, 0));
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_TEX"))
            { PushUndo(); el->skyTexPath = CopyToContent(std::string((const char*)pl->Data)); content_.clear(); ScanContent(); }
            ImGui::EndDragDropTarget();
        }
        if (ImGui::IsItemClicked())
        {
            std::string p = FFileDialog::OpenAsset();
            if (!p.empty()) { PushUndo(); el->skyTexPath = CopyToContent(p); content_.clear(); ScanContent(); }
        }
        if (!el->skyTexPath.empty() && ImGui::SmallButton("Clear Sky Image")) { PushUndo(); el->skyTexPath.clear(); }
        ImGui::Separator();

        // Time of day (sun position): one slider drives the whole day look
        // (sky gradient + light color/intensity) via applyTimeOfDay.
        ImGui::SeparatorText("Time of Day (sun position)");
        float tod = el->timeOfDay;
        const bool timeOfDayChanged = ImGui::SliderFloat("Hour (0=night 12=noon 24=night)", &tod, 0.0f, 24.0f, "%.1f h");
        SnapshotDetailsEditStart();
        if (timeOfDayChanged)
        { el->timeOfDay = tod; EnvironmentLightComponent::applyTimeOfDay(*el, tod); }
        auto preset = [&](const char* label, float h)
        {
            if (ImGui::SmallButton(label))
            { PushUndo(); el->timeOfDay = h; EnvironmentLightComponent::applyTimeOfDay(*el, h); }
        };
        preset("Sunrise", 7.0f);  ImGui::SameLine();
        preset("Noon",   12.0f);  ImGui::SameLine();
        preset("Sunset", 17.0f);  ImGui::SameLine();
        preset("Night",   0.0f);
        ImGui::Separator();

        ImGui::ColorEdit3("Sky Horizon", &el->horizonColor.x);  SnapshotDetailsEditStart();
        ImGui::ColorEdit3("Sky Zenith",  &el->zenithColor.x);   SnapshotDetailsEditStart();
        ImGui::DragFloat ("Sky Exponent", &el->skyExp, 0.02f, 0.05f, 8.0f); SnapshotDetailsEditStart();
        ImGui::TextDisabled("Drives hemisphere GI + sky (all render modes)");
    }
    else
        ImGui::TextDisabled("Position = actor transform (Root)");
}

void EditorEngine::DrawScriptDetails(AActor& actor, UScriptComponent& script)
{
    ImGui::SeparatorText("Script Component");
    bool enabled = script.IsEnabled();
    if (ImGui::Checkbox("Enabled", &enabled))
    { PushUndo(); script.SetEnabled(enabled); }

    const std::string current = script.ScriptPath().empty()
        ? "Unassigned" : script.ScriptPath().generic_string();
    ImGui::TextWrapped("Script: %s", current.c_str());
    if (!scriptValidation_.empty())
        ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.30f, 1.0f), "%s", scriptValidation_.c_str());
    else if (script.ScriptPath().empty())
        ImGui::TextDisabled("Validation: unassigned (valid; it will not execute)");
    else
        ImGui::TextDisabled("Validation: assigned for the next Play session");

    auto assign = [&](const std::filesystem::path& selected)
    {
        const auto result = AssignEditorLuaScript(script, selected, contentDir_, [&] { PushUndo(); });
        scriptValidation_ = result.validationMessage;
        if (result.succeeded) { content_.clear(); ScanContent(); }
    };

    ImGui::Button(script.ScriptPath().empty()
        ? "Assign Script  (drop / choose)" : "Change Script  (drop / choose)", ImVec2(-1, 0));
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_LUA"))
            assign(std::string(static_cast<const char*>(payload->Data)));
        ImGui::EndDragDropTarget();
    }
    if (ImGui::IsItemClicked()) ImGui::OpenPopup("PickScriptAsset");
    std::filesystem::path pickedScript;
    if (ImGui::BeginPopup("PickScriptAsset"))
    {
        bool any = false;
        for (size_t assetIndex = 0; assetIndex < content_.size(); ++assetIndex)
        {
            const FEditorContentAsset& entry = content_[assetIndex];
            if (entry.category == "Script")
            {
                any = true;
                const std::string label = entry.relativePath.generic_string();
                if (ImGui::MenuItem(label.c_str()))
                    pickedScript = SelectEditorScriptAsset(contentDir_, content_, assetIndex);
            }
        }
        if (!any) ImGui::TextDisabled("(no .lua files beneath Content/Scripts)");
        ImGui::EndPopup();
    }
    // Assignment refreshes content_; do it only after iteration has ended so
    // the popup never retains an invalidated vector reference/iterator.
    if (!pickedScript.empty()) assign(pickedScript);

    if (ImGui::Button("Import External .lua..."))
    {
        const std::string selected = FFileDialog::OpenLuaScript();
        if (!selected.empty()) assign(selected);
    }
    if (!script.ScriptPath().empty())
    {
        ImGui::SameLine();
        if (ImGui::Button("Clear"))
        { PushUndo(); script.ClearScriptPath(); scriptValidation_.clear(); }
    }
    if (ImGui::Button("Remove Component"))
    {
        PushUndo();
        if (actor.RemoveNonSpatialComponent(&script))
        { detailComp_ = DetailActor; scriptValidation_.clear(); }
    }
}

void EditorEngine::DrawAddComponentDetails(AActor& actor)
{
    ImGui::Spacing();
    if (ImGui::Button("+ Add Component")) ImGui::OpenPopup("AddComponent");
    if (ImGui::BeginPopup("AddComponent"))
    {
        if (!actor.physics && ImGui::MenuItem("Sphere Collision"))
        { PushUndo(); auto* s = new USphereComponent(&actor); s->radius = 1.0f; actor.SetPhysics(s); detailComp_ = DetailCollision; }
        if (!actor.physics && ImGui::MenuItem("Box Collision"))
        { PushUndo(); auto* b = new UBoxComponent(&actor); b->halfExtents = glm::vec3(1.0f); actor.SetPhysics(b); detailComp_ = DetailCollision; }
        if (actor.physics) ImGui::TextDisabled("(already has a collider)");
        if (ImGui::MenuItem("Script Component"))
        {
            PushUndo();
            actor.AddComponent<UScriptComponent>();
            detailComp_ = static_cast<int>(DetailScriptBase + actor.Components().size() - 1);
            scriptValidation_.clear();
        }
        ImGui::EndPopup();
    }
}

void EditorEngine::DrawViewport()
{
    viewportFocused_ = ImGui::IsWindowFocused();
    const FRenderFeatures& viewportFeatures = ActiveWorld().GetScene().renderFeatures;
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
    if (w < 16 || h < 16) { flying_ = false; return; }

    // Apply the editor fly-camera to the active world's camera for this render.
    UWorld& world = ActiveWorld();
    ACamera& cam = world.GetCamera();
    if (!playing_)
    {
        cam.eye = camEye_;
        cam.SetOrientation(camYaw_, camPitch_);
    }
    cam.SetFOV(60.0f, (float)w / (float)h);

    if (viewportTarget_.Kind() != ERenderTargetKind::TextureViewport ||
        !viewportTarget_.Resize(w, h, ContextGeneration()))
        viewportTarget_ = FRenderTarget::TextureViewport(w, h, ContextGeneration());

    FRenderQuality frameQuality = activeRS();
    frameQuality.depthView = depthView_;
    const FBackendSelection& backend =
        ResolveRayTracingBackend(world.GetScene().renderFeatures.rayTracingBackend);
    const FDeveloperRenderFrame developerFrame{&world, &cam, &viewportTarget_,
        &world.GetScene().renderFeatures, &frameQuality, &backend, ContextGeneration()};
    const bool shown = developerOverride_.Render(developerFrame, [&] { return worldRenderer_.Render(
        world, cam, viewportTarget_, world.GetScene().renderFeatures,
        frameQuality, backend, ContextGeneration()); });
    if (developerSettings_.legacyOverride != developerOverride_.ActiveOverride())
    {
        developerSettings_.legacyOverride = developerOverride_.ActiveOverride();
        developerSettings_.Save();
    }
    if (shown)
        ImGui::Image((ImTextureID)(intptr_t)viewportTarget_.ColorTexture(),
                     avail, ImVec2(0, 1), ImVec2(1, 0));
    else
        flying_ = false;

    // Content Browser -> viewport drops: a mesh spawns a new actor; a material is
    // applied to the actor under the cursor (ray-picked at the drop point).
    if (!playing_ && ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_MESH"))
            ImportAsset(std::string((const char*)pl->Data));
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("ASSET_MAT"))
        { PickActor(w, h); ApplyMaterialToSelected(std::string((const char*)pl->Data)); }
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

    const ACamera& cam = ActiveWorld().GetCamera();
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
