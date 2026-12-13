#include "FRenderScene.h"
#include "UMaterial.h"
#include "Material.h"
#include "UObjImporter.h"
#include "UMesh.h"
#include "ACamera.h"
#include "UWorld.h"
#include "AActor.h"
#include "UMeshComponent.h"
#include "URay.h"
#include "FArchive.h"
#include <glm/gtc/matrix_transform.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>

int main()
{
    int failures = 0;
    auto check = [&](bool ok, const char* name) {
        std::cout << (ok ? "PASS " : "FAIL ") << name << '\n';
        if (!ok) ++failures;
    };
    ACamera camera;
    camera.SetFOV(60.0f, 1.0f);
    FRenderCamera view;
    view.left = camera.l; view.rightPlane = camera.r;
    view.bottom = camera.b; view.top = camera.t; view.nearDistance = camera.d;
    FRenderMeshInstance box;
    box.hasBounds = true; box.boundsMin = glm::vec3(-0.5f); box.boundsMax = glm::vec3(0.5f);
    auto visibleAt = [&](glm::vec3 location) {
        box.modelTransform = glm::translate(glm::mat4(1.0f), location);
        return IsRenderMeshVisible(view, box);
    };
    check(visibleAt(glm::vec3(0, 0, -5)), "frustum front");
    check(!visibleAt(glm::vec3(0, 0, 5)), "frustum behind");
    check(!visibleAt(glm::vec3(20, 0, -5)), "frustum side");
    box.materialOverride.emplace();
    check(!visibleAt(glm::vec3(5, 0, -5)), "undisplaced side outside");
    box.materialOverride->bTessellation = true;
    check(visibleAt(glm::vec3(5, 0, -5)), "displaced side retained");
    box.materialOverride.reset();
    check(visibleAt(glm::vec3(3, 0, -5)), "frustum side straddle");
    check(visibleAt(glm::vec3(0, 0, -0.1f)), "frustum near straddle");
    check(!visibleAt(glm::vec3(0, 0, -1002)), "frustum beyond far");

    auto cube = std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(0.5f)));
    auto cubeUnit = std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(1.0f)));
    auto plane = std::unique_ptr<UMesh>(UMesh::GeneratePlane(glm::vec2(5.0f)));
    auto bakedCube = std::unique_ptr<UMesh>(UMesh::LoadBinary("Engine/Content/BasicShapes/Cube.mesh"));
    auto bakedPlane = std::unique_ptr<UMesh>(UMesh::LoadBinary("Engine/Content/BasicShapes/Plane.mesh"));
    auto matchesNormals = [](const UMesh& mesh) {
        for (std::size_t i=0;i+2<mesh.indices.size();i+=3) {
            const auto& a=mesh.vertices[mesh.indices[i]]; const auto& b=mesh.vertices[mesh.indices[i+1]]; const auto& c=mesh.vertices[mesh.indices[i+2]];
            if (glm::dot(glm::cross(b.position-a.position,c.position-a.position),a.normal+b.normal+c.normal)<=0.0f) return false;
        }
        return true;
    };
    check(bakedCube && bakedCube->indices==cubeUnit->indices && matchesNormals(*cubeUnit) && matchesNormals(*bakedCube), "generated and baked cube winding follows normals");
    check(bakedPlane && bakedPlane->indices==plane->indices && matchesNormals(*plane) && matchesNormals(*bakedPlane), "generated and baked plane winding follows normals");
    auto hitBothSides = [](UMesh& mesh) {
        float t,u,v; int tri; const glm::mat4 identity(1.0f);
        return mesh.intersect(URay({0.2f,0.1f,3},{0,0,-1}),identity,t,tri,u,v) &&
               mesh.intersect(URay({0.2f,0.1f,-3},{0,0,1}),identity,t,tri,u,v);
    };
    check(hitBothSides(*cubeUnit), "CPU picking intersects cube from both directions");
    cubeUnit->BuildBVH();
    check(hitBothSides(*cubeUnit), "BVH picking intersects cube from both directions");
    UWorld world;
    auto addCube = [&](float z, bool twoSided) {
        auto* actor = new AActor;
        auto* component = new UMeshComponent;
        component->mesh = cube.get(); component->hasMaterialOverride = true;
        component->materialOverride.twoSided = twoSided;
        actor->SetMesh(component); actor->SetActorLocation(glm::vec3(0, 0, z));
        world.Spawn(actor);
    };
    addCube(-5, true); addCube(5, false);
    const FRenderScene scene = ExtractRenderScene(world, camera);
    check(scene.meshes.size() == 2 && scene.visibleMeshIndices.size() == 1 &&
          scene.culledInstances == 1, "raster cull retains complete ray mesh list");
    check(scene.meshes[0].materialOverride && scene.meshes[0].materialOverride->twoSided,
          "override two-sided reaches render snapshot");

    const auto dir = std::filesystem::temp_directory_path() / "engine-culling-data-test";
    std::filesystem::create_directories(dir);
    const auto obj = dir / "flipped.obj";
    {
        std::ofstream out(obj);
        out << "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 -1\nf 1//1 2//1 3//1\n";
    }
    std::unique_ptr<UMesh> mesh(UObjImporter::Load(obj.string().c_str()));
    check(mesh && mesh->indices.size() == 3 && mesh->indices[1] == 2 && mesh->indices[2] == 1,
          "import winding matches file normals");
    {
        std::ofstream out(obj);
        out << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    }
    mesh.reset(UObjImporter::Load(obj.string().c_str()));
    check(mesh && mesh->indices.size() == 3 && mesh->indices[1] == 1 && mesh->indices[2] == 2,
          "import without file normals preserves winding");

    const auto path = dir / "two-sided.material";
    Material material; material.twoSided = true;
    check(UMaterial::Save(path.string(), material), "material save");
    std::ifstream saved(path); std::stringstream contents; contents << saved.rdbuf(); saved.close();
    Material loaded; FLoadArchive archive(contents.str()); loaded.Serialize(archive);
    check(loaded.twoSided, "material two-sided round trip");
    const auto legacy = dir / "legacy.material";
    { std::ofstream out(legacy); out << "MaterialFormat = 2\n"; }
    Material* old = UMaterial::Resolve(legacy.string());
    check(old && !old->twoSided, "missing two-sided defaults false");
    std::filesystem::remove(obj);
    std::filesystem::remove(path);
    std::filesystem::remove(legacy);
    std::filesystem::remove(dir);
    std::cout << "Culling data failures: " << failures << '\n';
    return failures ? 1 : 0;
}
