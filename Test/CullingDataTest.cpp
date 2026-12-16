#include "FRenderScene.h"
#include "UMaterial.h"
#include "Material.h"
#include "UObjImporter.h"
#include "UMesh.h"
#include "ACamera.h"
#include "UWorld.h"
#include "AActor.h"
#include "UMeshComponent.h"
#include "PointLightComponent.h"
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
    box.maxDrawDistance = 5.f;
    box.modelTransform = glm::translate(glm::mat4(1.f), glm::vec3(0, 0, -6));
    check(!IsRenderMeshWithinDistance(view, box), "distance excludes box beyond limit");
    box.materialOverride.emplace(); box.materialOverride->bTessellation = true;
    check(IsRenderMeshWithinDistance(view, box), "displacement expands distance bounds");
    box.materialOverride.reset(); box.maxDrawDistance = 0.f;
    check(IsRenderMeshWithinDistance(view, box), "zero distance is unlimited");
    check(!IsRenderMeshWithinRadius(box, glm::vec3(0), 4.f), "point radius rejects distant box");
    check(IsRenderMeshWithinRadius(box, glm::vec3(0), 0.f), "zero point radius is unlimited");
    box.materialOverride.emplace(); box.materialOverride->bTessellation = true;
    check(IsRenderMeshWithinRadius(box, glm::vec3(0), 4.f), "displacement expands point radius bounds");
    box.materialOverride.reset();
    check(IsRenderMeshInClipVolume(box, glm::mat4(1.f)) == false, "shadow clip rejects distant box");
    box.materialOverride.emplace(); box.materialOverride->bTessellation = true;
    box.materialOverride->displacementMagnitude = 6.f;
    check(IsRenderMeshInClipVolume(box, glm::mat4(1.f)), "displaced spike remains in shadow clip volume");
    box.materialOverride.reset();
    box.modelTransform = glm::mat4(1.f);
    check(IsRenderMeshInClipVolume(box, glm::mat4(1.f)), "shadow clip retains intersecting box");
    check(visibleAt(glm::vec3(3, 0, -5)), "frustum side straddle");
    check(visibleAt(glm::vec3(0, 0, -0.1f)), "frustum near straddle");
    check(!visibleAt(glm::vec3(0, 0, -1002)), "frustum beyond far");

    camera.orthographic=true; camera.orthoHeight=10.f; camera.SetFOV(60.f, 2.f);
    const URay leftRay=camera.generateRay(0, 4, 20, 10), rightRay=camera.generateRay(19, 4, 20, 10);
    check(glm::length(leftRay.direction-rightRay.direction)<1.e-6f && rightRay.origin.x-leftRay.origin.x>18.f,
          "orthographic rays are parallel and span viewport");
    view.orthographic=true; view.left=camera.l; view.rightPlane=camera.r; view.bottom=camera.b; view.top=camera.t;
    check(visibleAt(glm::vec3(9,0,-5)) && visibleAt(glm::vec3(9,0,-500)) && !visibleAt(glm::vec3(11,0,-5)),
          "orthographic culling is independent of depth");
    glm::mat4 glCorrection(1.f); glCorrection[0][0]=-1.f; glCorrection[1][1]=-1.f; glCorrection[3][3]=-1.f;
    const glm::mat4 projection=BuildViewProjection(view,glCorrection);
    const glm::vec4 nearPoint=projection*glm::vec4(5,2,-5,1), farPoint=projection*glm::vec4(5,2,-500,1);
    check(glm::length(glm::vec2(nearPoint)/nearPoint.w-glm::vec2(farPoint)/farPoint.w)<1.e-6f && nearPoint.w>0.f && farPoint.z/farPoint.w>nearPoint.z/nearPoint.w,
          "orthographic projection preserves screen position and depth");

    auto cube = std::unique_ptr<UMesh>(UMesh::GenerateCube(glm::vec3(0.5f)));
    {
        UMeshComponent component;
        component.mesh = cube.get();
        component.SetRelativeLocation({0,0,-6});
        component.MaxDrawDistance = 5.f;
        FRenderCamera perspective;
        cube->materials.resize(2);
        check(!IsRenderMeshComponentVisible(perspective, component), "component culling applies draw distance");
        cube->materials[1].bTessellation = true;
        check(IsRenderMeshComponentVisible(perspective, component), "component culling accounts for displacement in a mesh slot");
        component.hasMaterialOverride = true;
        check(!IsRenderMeshComponentVisible(perspective, component), "component override replaces mesh-slot reach");
        component.materialOverride = cube->materials[1];
        check(IsRenderMeshComponentVisible(perspective, component), "component culling uses override displacement");
        cube->materials.clear();
    }
    {
        glm::vec3 lo,hi,againLo,againHi;
        check(cube->LocalBounds(lo,hi), "mesh local bounds exist");
        const float originalX=cube->vertices.front().position.x;
        cube->vertices.front().position.x=50.f;
        check(cube->LocalBounds(againLo,againHi) && againHi==hi, "shared mesh bounds reused within geometry revision");
        cube->MarkGeometryDirty();
        check(cube->LocalBounds(againLo,againHi) && againHi.x==50.f, "shared mesh bounds refresh after geometry revision");
        cube->vertices.front().position.x=originalX; cube->MarkGeometryDirty();
        box.maxDrawDistance=1.f; view.eye={0,4000,0}; view.orthographic=true;
        check(IsRenderMeshWithinDistance(view,box), "orthographic view ignores synthetic eye for max draw distance");
        box.maxDrawDistance=0.f;
    }
    camera.orthographic=false; camera.SetFOV(60.f,1.f);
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
    PointLightComponent pointLight;
    pointLight.AttenuationRadius = 8.f;
    FSaveArchive savePoint; pointLight.Serialize(savePoint);
    PointLightComponent loadedPoint; FLoadArchive loadPoint(savePoint.str()); loadedPoint.Serialize(loadPoint);
    check(loadedPoint.AttenuationRadius == 8.f, "point radius serializes");
    PointLightComponent legacyPoint; FLoadArchive loadLegacyPoint(""); legacyPoint.Serialize(loadLegacyPoint);
    check(legacyPoint.AttenuationRadius == 0.f, "point radius legacy default is unlimited");
    UMeshComponent original;
    original.MaxDrawDistance = 12.f; original.bCastShadow = false;
    FSaveArchive saveComponent; original.Serialize(saveComponent);
    UMeshComponent loadedComponent; FLoadArchive loadComponent(saveComponent.str()); loadedComponent.Serialize(loadComponent);
    check(loadedComponent.MaxDrawDistance == 12.f && !loadedComponent.bCastShadow,
          "primitive culling settings serialize");
    UMeshComponent legacyComponent; FLoadArchive legacyComponentArchive(""); legacyComponent.Serialize(legacyComponentArchive);
    check(legacyComponent.MaxDrawDistance == 0.f && legacyComponent.bCastShadow,
          "legacy primitive culling defaults");
    UWorld world;
    auto addCube = [&](float z, bool twoSided) {
        auto* actor = new AActor;
        auto* component = new UMeshComponent;
        component->mesh = cube.get(); component->hasMaterialOverride = true;
        component->materialOverride.twoSided = twoSided;
        actor->SetMesh(component); actor->SetActorLocation(glm::vec3(0, 0, z));
        world.Spawn(actor);
        return component;
    };
    auto* nearCube = addCube(-5, true); addCube(5, false);
    const FRenderScene scene = ExtractRenderScene(world, camera);
    check(scene.meshes.size() == 2 && scene.visibleMeshIndices.size() == 1 &&
          scene.culledInstances == 1, "raster cull retains complete ray mesh list");
    check(scene.meshes[0].materialOverride && scene.meshes[0].materialOverride->twoSided,
          "override two-sided reaches render snapshot");
    nearCube->MaxDrawDistance = 1.f;
    auto distanceScene = ExtractRenderScene(world, camera);
    check(distanceScene.meshes.size() == 2 && distanceScene.visibleMeshIndices.empty() &&
          distanceScene.culledDepthDraws == 2 && distanceScene.culledBaseDraws == 2,
          "distance cull counts opaque depth and base draws while retaining ray set");
    camera.eye.z = -4.f;
    distanceScene = ExtractRenderScene(world, camera);
    check(distanceScene.visibleMeshIndices.size() == 1 && distanceScene.culledDepthDraws == 1,
          "near camera retains bounded opaque draw");
    camera.eye.z = 0.f;
    nearCube->materialOverride.blendMode = EMaterialBlendMode::Translucent;
    nearCube->materialOverride.opacity = .5f;
    distanceScene = ExtractRenderScene(world, camera);
    check(distanceScene.visibleMeshIndices.empty() && distanceScene.culledTranslucencyDraws == 1,
          "distance cull counts translucent draw");
    camera.eye.z = -4.f;
    distanceScene = ExtractRenderScene(world, camera);
    check(distanceScene.visibleMeshIndices.size() == 1 && distanceScene.culledTranslucencyDraws == 0,
          "near camera retains bounded translucent draw");
    camera.eye.z = 0.f;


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
