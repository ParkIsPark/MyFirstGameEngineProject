#include "UMesh.h"
#include "UMaterial.h"
#include "FArchive.h"
#include "MaterialShading.h"
#include "URay.h"
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cmath>
#include <memory>
#include <vector>

template<class T> static void Write(std::ostream& out, const T& value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(value));
}
static void WriteMaterial(std::ostream& out, const Material& m) {
    const auto ph=ToPhong(m);
    Write(out,ph.ka); Write(out,ph.kd); Write(out,ph.ks); Write(out,ph.shininess);
    Write(out,ph.km); Write(out,m.emissive);
    const std::uint32_t n=0; Write(out,n); const std::int32_t wrap=0; Write(out,wrap); Write(out,m.uvTiling);
}
static void WriteV1(const std::filesystem::path& path, const UMesh& mesh) {
    std::ofstream out(path,std::ios::binary); out.write("UMSH",4);
    const std::uint32_t version=1; Write(out,version);
    const auto vertexCount=static_cast<std::uint32_t>(mesh.vertices.size()); Write(out,vertexCount);
    for (const auto& v : mesh.vertices) { Write(out,v.position); Write(out,v.normal); Write(out,v.uv); }
    const auto indexCount=static_cast<std::uint32_t>(mesh.indices.size()); Write(out,indexCount);
    for (auto i : mesh.indices) Write(out,i);
    const auto materialCount=static_cast<std::uint32_t>(mesh.materials.size()); Write(out,materialCount);
    for (const auto& m : mesh.materials) WriteMaterial(out,m);
    const auto triangleCount=static_cast<std::uint32_t>(mesh.triMaterial.size()); Write(out,triangleCount);
    for (auto slot : mesh.triMaterial) Write(out,slot);
    assert(out);
}
// Exercise the actual TCS level function with GLM and synthetic clip inputs.
namespace PatchLevelTest {
using namespace glm;
static struct { vec4 gl_Position; } gl_in[3];
static constexpr int gl_MaxTessGenLevel = 64;
static vec4 uPatchViewport(320,240,1,0), uDisplacement(0);
static mat4 uViewProjection(1), uLevelProjection(1);
static vec4 uLevelEye(0,0,0,.1f);
static vec3 positions[3];
static vec3 receiverPosition(int i) { return positions[i]; }
static vec3 patchPixels;
static bool behindCamera = false;
static vec4 receiverClip(int vertex) {
    return behindCamera ? vec4(positions[vertex],-positions[vertex].z) : gl_in[vertex].gl_Position;
}
static float gl_TessLevelOuter[3], gl_TessLevelInner[1];
#define precise
#define TESS_CODE(code) code
#include "../Shaders/Vulkan/Include/PatchLevels.glsl"
#undef TESS_CODE
#undef precise
static void Run() {
    gl_in[0].gl_Position = vec4(-.5f,-.5f,.5f,1);
    gl_in[1].gl_Position = vec4(1,-1,1,2);
    gl_in[2].gl_Position = vec4(0,0,.5f,1);
    patchLevels();
    const float shared = gl_TessLevelOuter[2];
    assert(shared == 20.f && gl_TessLevelInner[0] == shared);
    std::swap(gl_in[0], gl_in[1]);
    patchLevels();
    assert(gl_TessLevelInner[0] == 0.f); // Back-facing.
    uDisplacement = vec4(.5f,.5f,0,1);
    patchLevels();
    assert(gl_TessLevelInner[0] > 0.f); // A displaced wall can face the eye.
    uDisplacement = vec4(0);
    positions[0] = vec3(0,0,1);
    positions[1] = vec3(2,0,1);
    const vec4 behind(0,0,0,-1);
    const float close = edgePixels(behind, behind, 0, 1);
    assert(close == 8.f * 8.f && close == edgePixels(behind, behind, 1, 0));
    // The same triangle is front-facing in light space but behind the eye.
    positions[2] = vec3(0,2,1);
    behindCamera = true;
    std::swap(gl_in[0], gl_in[1]);
    patchLevels();
    assert(gl_TessLevelInner[0] == 8.f);
    std::swap(gl_in[0], gl_in[1]);
    behindCamera = false;
    positions[0].z = positions[1].z = 100;
    assert(edgePixels(behind, behind, 0, 1) < close);
    positions[0] = vec3(0);
    assert(edgePixels(vec4(0), vec4(1), 0, 1) == 16.f * 8.f);
    gl_in[2].gl_Position = vec4(0,-2,.5f,1);
    patchLevels();
    assert(gl_TessLevelOuter[2] == shared && gl_TessLevelInner[0] > shared);
    for (auto& v : gl_in) v.gl_Position.x += 3.f*v.gl_Position.w;
    patchLevels();
    assert(gl_TessLevelInner[0] == 0.f && !gl_TessLevelOuter[0] && !gl_TessLevelOuter[1] && !gl_TessLevelOuter[2]);
}
}
int main() {
    PatchLevelTest::Run();
    std::unique_ptr<UMesh> cube(UMesh::GenerateCube(glm::vec3(1)));
    assert(cube->vertices.size() == 24);
    for (const auto& v : cube->vertices) {
        assert(glm::length(v.displacementNormal - glm::normalize(v.position)) < 1e-5f);
        int split = 0;
        for (const auto& other : cube->vertices) {
            if (v.position != other.position || &v == &other) continue;
            assert(glm::dot(v.normal, other.normal) == 0.f);
            assert(v.displacementNormal == other.displacementNormal && v.displacementUV == other.displacementUV);
            ++split;
        }
        assert(split == 2);
    }
    std::unique_ptr<UMesh> quad(UMesh::GeneratePlane(glm::vec2(2.0f)));
    for (const auto& v : quad->vertices) {
        assert(glm::length(glm::vec3(v.tangent) - glm::vec3(1,0,0)) < 1e-5f);
        assert(std::abs(glm::dot(v.normal, glm::vec3(v.tangent))) < 1e-5f);
        assert(v.tangent.w == -1.0f);
    }
    std::unique_ptr<UMesh> sphere(UMesh::GenerateSphere(1.0f, 28, 14));
    for (int row = 0; row < 12; ++row)
        assert(glm::length(glm::vec3(sphere->vertices[row * 28].tangent) -
                           glm::vec3(sphere->vertices[row * 28 + 27].tangent)) < 1e-5f);
    std::vector<FPatchVertex> points;
    std::vector<uint32_t> elements;
    sphere->BuildPatchGeometry(points, elements);
    for (int row = 0; row < 12; ++row) {
        const auto& first = points[row * 28].vertex;
        const auto& last = points[row * 28 + 27].vertex;
        assert(first.position == last.position && first.displacementNormal == last.displacementNormal);
        assert(first.displacementUV == last.displacementUV && first.uv.x == 0 && last.uv.x == 1);
    }
    const Material defaults;
    for (const char* name : {"Cube.mesh", "Plane.mesh", "Sphere.mesh"}) {
        const auto asset = std::filesystem::path("Engine/Content/BasicShapes") / name;
        std::ifstream header(asset, std::ios::binary);
        std::uint32_t version = 0;
        assert(header.seekg(4) && header.read(reinterpret_cast<char*>(&version), sizeof(version)) && version == 4);
        std::unique_ptr<UMesh> shape(UMesh::LoadBinary(asset.string().c_str()));
        assert(shape && shape->material.baseColor == defaults.baseColor && shape->material.roughness == defaults.roughness);
    }
    const auto root=std::filesystem::temp_directory_path()/"mesh-section-test";
    std::filesystem::create_directories(root);
    // PPM is generated at test time: every slot must load the original bytes,
    // while the GPU probe separately verifies linear versus sRGB sampling.
    const auto image = root / "slots.ppm", materialPath = root / "slots.material";
    { std::ofstream out(image, std::ios::binary); out << "P6\n1 1\n255\n"; const unsigned char rgb[] = {128,64,192}; out.write(reinterpret_cast<const char*>(rgb),3); }
    Material mapped; mapped.diffuseTexPath = image.generic_string();
    mapped.normalTexPath = mapped.ormTexPath = mapped.emissiveTexPath = mapped.displacementTexPath = mapped.diffuseTexPath;
    assert(!mapped.bTessellation && mapped.displacementMagnitude == 4 && mapped.displacementCenter == 0.5f);
    mapped.bTessellation = true; mapped.displacementMagnitude = 2; mapped.displacementCenter = 0.25f;
    FSaveArchive saved; mapped.Serialize(saved);
    Material restored; FLoadArchive input(saved.str()); restored.Serialize(input);
    assert(restored.diffuseTexPath == mapped.diffuseTexPath && restored.normalTexPath == mapped.normalTexPath &&
           restored.ormTexPath == mapped.ormTexPath && restored.emissiveTexPath == mapped.emissiveTexPath);
    assert(restored.displacementTexPath == mapped.displacementTexPath && restored.bTessellation &&
           restored.displacementMagnitude == 2 && restored.displacementCenter == 0.25f);
    assert(UMaterial::Save(materialPath.string(), mapped));
    const Material* loadedMaps = UMaterial::Resolve(materialPath.string());
    const std::vector<unsigned char> expected = {128,64,192};
    assert(loadedMaps && loadedMaps->texData == expected && loadedMaps->normalPixels.data == expected &&
           loadedMaps->ormPixels.data == expected && loadedMaps->emissivePixels.data == expected && loadedMaps->displacementPixels.data == expected);
    const auto v1=root/"v1.mesh", v2=root/"v2.mesh", v3=root/"v3.mesh", broken=root/"broken.mesh";
    UMesh original; original.materials.resize(2);
    for (unsigned i=0;i<12;++i) { Vertex v{}; v.position={static_cast<float>((i/3)*3+(i%3==1?1:0)),static_cast<float>(i%3==2?1:0),0}; v.normal={static_cast<float>(i/3),0,1}; v.uv={static_cast<float>(i),0}; original.vertices.push_back(v); original.indices.push_back(i); }
    original.triMaterial={1,0,1,0}; WriteV1(v1,original);
    std::unique_ptr<UMesh> loaded(UMesh::LoadBinary(v1.string().c_str()));
    assert(loaded && loaded->Sections().size()==2);
    assert((loaded->indices==std::vector<std::uint32_t>{3,4,5,9,10,11,0,1,2,6,7,8}));
    assert((loaded->triMaterial==std::vector<std::uint32_t>{0,0,1,1}));
    const auto& sections=loaded->Sections();
    assert(sections[0].firstIndex==0 && sections[0].indexCount==6 && sections[0].materialSlot==0);
    assert(sections[1].firstIndex==6 && sections[1].indexCount==6 && sections[1].materialSlot==1);
    assert(loaded->getUVAt(0,0,0).x==3 && loaded->getUVAt(2,0,0).x==0);
    assert(std::fabs(loaded->getNormalAt(0,0,0).x-0.7071068f)<0.0001f && loaded->getNormalAt(2,0,0).x==0);
    float t=0,u=0,v=0; int triangle=-1;
    assert(loaded->intersect(URay({3.2f,.2f,1},{0,0,-1}),glm::mat4(1.0f),t,triangle,u,v));
    assert(triangle==0 && &loaded->materialForTri(triangle)==&loaded->materials[0]);
    const auto revision=loaded->GeometryRevision(); loaded->MarkGeometryDirty();
    assert(loaded->GeometryRevision()==revision+1 && loaded->indices[0]==3 && loaded->indices[6]==0);
    assert(loaded->SaveBinary(v2.string().c_str()));
    std::ifstream in(v2,std::ios::binary); std::vector<char> bytes((std::istreambuf_iterator<char>(in)),{}); in.close();
    assert(bytes.size()>32 && bytes[4]==4); std::unique_ptr<UMesh> roundtrip(UMesh::LoadBinary(v2.string().c_str()));
    assert(roundtrip && roundtrip->vertices[0].tangent == loaded->vertices[0].tangent);
    assert(roundtrip && roundtrip->indices==loaded->indices && roundtrip->triMaterial==loaded->triMaterial && roundtrip->Sections().size()==2);
    // Derive a legacy v3 fixture by removing the four tangent floats per vertex.
    std::vector<char> legacy(bytes.begin(), bytes.begin() + 12);
    legacy[4] = 3;
    const std::size_t vertexStride = 12 + 12 + 8 + 16;
    for (std::size_t i = 0; i < loaded->vertices.size(); ++i) {
        const auto begin = bytes.begin() + 12 + i * vertexStride;
        legacy.insert(legacy.end(), begin, begin + 32);
    }
    legacy.insert(legacy.end(), bytes.begin() + 12 + loaded->vertices.size() * vertexStride, bytes.end());
    { std::ofstream out(v3,std::ios::binary); out.write(legacy.data(), legacy.size()); }
    std::unique_ptr<UMesh> fromV3(UMesh::LoadBinary(v3.string().c_str()));
    assert(fromV3 && fromV3->vertices.size() == loaded->vertices.size());
    for (const auto& vertex : fromV3->vertices) {
        assert(std::abs(glm::length(glm::vec3(vertex.tangent)) - 1.0f) < 1e-5f);
        assert(std::abs(glm::dot(glm::normalize(vertex.normal), glm::vec3(vertex.tangent))) < 1e-5f);
    }
    loaded->materials[1] = mapped;
    assert(loaded->SaveBinary(v2.string().c_str()));
    std::unique_ptr<UMesh> extended(UMesh::LoadBinary(v2.string().c_str()));
    assert(extended && !extended->materials[0].bTessellation && extended->materials[1].bTessellation &&
           extended->materials[1].displacementTexPath == mapped.displacementTexPath &&
           extended->materials[1].displacementMagnitude == 2 && extended->materials[1].displacementCenter == 0.25f);
    loaded->materials[1].specular = 0.25f;
    assert(loaded->SaveBinary(v2.string().c_str()));
    std::unique_ptr<UMesh> withSpecular(UMesh::LoadBinary(v2.string().c_str()));
    assert(withSpecular && withSpecular->materials[0].specular == 0.5f &&
           withSpecular->materials[1].specular == 0.25f && withSpecular->materials[1].bTessellation);
    bytes[bytes.size()-12]=0; // second section firstIndex becomes invalid
    { std::ofstream out(broken,std::ios::binary); out.write(bytes.data(),bytes.size()); }
    assert(!UMesh::LoadBinary(broken.string().c_str()));
    std::filesystem::remove(image); std::filesystem::remove(materialPath);
    std::filesystem::remove(v1); std::filesystem::remove(v2); std::filesystem::remove(v3); std::filesystem::remove(broken); std::filesystem::remove(root);
    std::cout << "Mesh sections: stable order, v1/v4/v5/v6 round trips and tessellation levels PASS\n";
}
