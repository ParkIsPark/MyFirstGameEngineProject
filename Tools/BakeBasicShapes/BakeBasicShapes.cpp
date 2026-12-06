#include "UMesh.h"
#include <filesystem>
#include <memory>
#include <cstdio>

int main()
{
    std::filesystem::create_directories("Engine/Content/BasicShapes");
    std::unique_ptr<UMesh> cube(UMesh::GenerateCube(glm::vec3(1.0f)));
    std::unique_ptr<UMesh> plane(UMesh::GeneratePlane(glm::vec2(5.0f)));
    std::unique_ptr<UMesh> sphere(UMesh::GenerateSphere(1.0f, 28, 14));
    if (!cube->SaveBinary("Engine/Content/BasicShapes/Cube.mesh") ||
        !plane->SaveBinary("Engine/Content/BasicShapes/Plane.mesh") ||
        !sphere->SaveBinary("Engine/Content/BasicShapes/Sphere.mesh"))
    {
        std::fprintf(stderr, "Could not save basic shapes.\n");
        return 1;
    }
    return 0;
}
