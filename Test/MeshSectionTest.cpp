#include "UMesh.h"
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
int main() {
    const Material defaults;
    for (const char* name : {"Cube.mesh", "Plane.mesh", "Sphere.mesh"}) {
        const auto asset = std::filesystem::path("Engine/Content/BasicShapes") / name;
        std::ifstream header(asset, std::ios::binary);
        std::uint32_t version = 0;
        assert(header.seekg(4) && header.read(reinterpret_cast<char*>(&version), sizeof(version)) && version == 3);
        std::unique_ptr<UMesh> shape(UMesh::LoadBinary(asset.string().c_str()));
        assert(shape && shape->material.baseColor == defaults.baseColor && shape->material.roughness == defaults.roughness);
    }
    const auto root=std::filesystem::temp_directory_path()/"mesh-section-test";
    std::filesystem::create_directories(root);
    const auto v1=root/"v1.mesh", v2=root/"v2.mesh", broken=root/"broken.mesh";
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
    assert(bytes.size()>32 && bytes[4]==3); std::unique_ptr<UMesh> roundtrip(UMesh::LoadBinary(v2.string().c_str()));
    assert(roundtrip && roundtrip->indices==loaded->indices && roundtrip->triMaterial==loaded->triMaterial && roundtrip->Sections().size()==2);
    bytes[bytes.size()-12]=0; // second section firstIndex becomes invalid
    { std::ofstream out(broken,std::ios::binary); out.write(bytes.data(),bytes.size()); }
    assert(!UMesh::LoadBinary(broken.string().c_str()));
    std::filesystem::remove(v1); std::filesystem::remove(v2); std::filesystem::remove(broken); std::filesystem::remove(root);
    std::cout << "Mesh sections: stable order, v1/v3 round trip and validation PASS\n";
}
