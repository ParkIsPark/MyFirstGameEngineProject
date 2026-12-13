// Build Engine.sln Debug Win32 and run Test/RunStandaloneTests.ps1 -Name RayBVHTest
#include "BVH.h"
#include "FRaySceneCache.h"
#include "FRenderScene.h"
#include "UMesh.h"
#include "URay.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <limits>
#include <stdexcept>

namespace {
using glm::vec3;
using glm::vec2;
std::mt19937 generator(73217);
float R() { return std::uniform_real_distribution<float>(-1.f,1.f)(generator); }
vec3 V() { return {R(),R(),R()}; }
void Require(bool okay, const char* what) { if (!okay) throw std::runtime_error(what); }

float Cost(const BVH& b, int node, std::vector<int>& seen)
{
    const auto& n = b.nodes.at(node);
    const auto d = n.bbMax-n.bbMin;
    const float area = d.x*d.y + d.y*d.z + d.z*d.x;
    if (n.rightOrTriCount > 0) {
        for (int j=0; j<n.rightOrTriCount; ++j)
            ++seen.at(b.triIndices.at(n.leftOrTriStart+j));
        return area*n.rightOrTriCount;
    }
    float total = area;
    for (int child : {n.leftOrTriStart,-n.rightOrTriCount}) {
        const auto& c = b.nodes.at(child);
        for (int a=0; a<3; ++a)
            Require(c.bbMin[a]>=n.bbMin[a] && c.bbMax[a]<=n.bbMax[a],"child escapes parent");
        total += Cost(b,child,seen);
    }
    return total;
}

void Check(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices,
           const UMesh* soup=nullptr)
{
    std::vector<vec3> positions;
    for (const auto& v : vertices) positions.push_back(v.position);
    const auto* p=positions.data();
    const auto* id=indices.data();
    const int count=int(indices.size()/3);
    BVH tree, repeat;
    tree.BuildSAH(p,id,count);
    repeat.BuildSAH(p,id,count);
    Require(tree.nodes.size()==repeat.nodes.size() && tree.triIndices==repeat.triIndices &&
        !std::memcmp(tree.nodes.data(),repeat.nodes.data(),tree.nodes.size()*sizeof(BVHNode)),"non-deterministic build");
    Require(tree.Depth()<=56 && tree.nodes.size()<=2*count-1,"tree limits");
    std::vector<int> seen(count);
    const float cost=Cost(tree,0,seen);
    for (auto x : seen) Require(x==1,"triangle coverage");
    if (soup) {
        BVH median;
        median.Build(*soup);
        float ratio=cost/Cost(median,0,seen);
        std::printf("soup SAH / median = %.5f\n",ratio);
        Require(ratio<=1,"SAH cost");
    }
    const auto& root=tree.nodes.front();
    const auto center=(root.bbMin+root.bbMax)*.5f;
    const auto radius=(root.bbMax-root.bbMin)*.5f;
    for (int i=0; i<10000; ++i) {
        const auto target=center+V()*radius;
        URay r(center+glm::normalize(V())*(glm::length(radius)*2),V());
        r.direction=glm::normalize(target-r.origin);
        if (i%10==9) r.origin=target;
        else if (i%10>=7) {
            r.direction=vec3(0);
            r.direction[i%3]=1;
            r.origin=target-r.direction*4.f;
        }
        int tri=-1, best=-1;
        float distance=FLT_MAX, brute=FLT_MAX, u,v;
        const bool hit=tree.Intersect(r,p,id,distance,tri,u,v);
        for (int t=0; t<count; ++t) {
            float x;
            if (BVH::RayTriangle(r.origin,r.direction,p[id[3*t]],p[id[3*t+1]],p[id[3*t+2]],x,u,v) && x<brute)
                { brute=x; best=t; }
        }
        Require(hit==(best>=0) && distance==brute,"BVH hit differs");
        if (hit && tri!=best) {
            float x;
            Require(BVH::RayTriangle(r.origin,r.direction,p[id[3*tri]],p[id[3*tri+1]],p[id[3*tri+2]],x,u,v)
                && x==brute,"invalid hit tie");
        }
    }
    std::printf("%d triangles, depth=%d, 10000 rays matched\n",count,tree.Depth());
}

FRenderMeshInstance Instance(UMesh& mesh, unsigned id, int dimension=0)
{
    auto& source=mesh.material;
    if (dimension) {
        source.bTessellation=true;
        source.displacementMagnitude=.24f;
        auto& map=source.displacementPixels;
        map.width=map.height=dimension;
        map.channels=1;
        for (int y=0; y<dimension; ++y) for (int x=0; x<dimension; ++x)
            map.data.push_back(static_cast<unsigned char>(128.f+127.f*
                std::cos((x+.5f)*6.2831853f/dimension)*std::cos((y+.5f)*6.2831853f/dimension)));
        source.MarkRuntimeDirty();
    }
    FRenderMeshInstance instance;
    instance.mesh=&mesh;
    instance.materialOverride=ResolveRenderMaterial(source);
    instance.objectIdentity=instance.materialOverrideIdentity=id;
    instance.componentIdentity=id;
    return instance;
}

void Shape()
{
    std::unique_ptr<UMesh> cube(UMesh::GenerateCube(vec3(1)));
    FDisplacementBake baker;
    baker.Begin();
    auto instance=Instance(*cube,1,128);
    auto r=baker.Resolve(instance);
    Require(r && r->level==64,"chart level");
    auto mesh=baker.Bake(instance,*r);
    Require(mesh.uniform && mesh.indices.size()==12*64*64*3,"chart subdivisions");
    std::map<std::tuple<int,int,int>,vec3> seams;
    int shared=0;
    float peak=0;
    for (const auto& v : mesh.vertices) {
        const auto p=v.position;
        const auto extent=std::max({std::abs(p.x),std::abs(p.y),std::abs(p.z)});
        const auto base=p/extent;
        const float expected=.12f*std::cos(6.2831853f*v.uv.x)*std::cos(6.2831853f*v.uv.y);
        peak=std::max(peak,std::abs((extent-1)*glm::length(base)-expected));
        auto entry=seams.emplace(std::make_tuple(std::lround(base.x*32),std::lround(base.y*32),
            std::lround(base.z*32)),p);
        if (!entry.second) {
            ++shared;
            Require(!std::memcmp(&entry.first->second,&p,sizeof(p)),"split edge");
        }
    }
    std::printf("chart error=%.7f shared=%d\n",peak,shared);
    Require(peak<=.015f && shared>1000,"chart relief");
    FRenderScene scene;
    scene.meshes={instance};
    FRaySceneCache cache;
    Require(cache.Prepare(scene,true).instanceTexels[5].w==1.f,"baked cube open");
}

void MixedSlots()
{
    std::unique_ptr<UMesh> plane(UMesh::GeneratePlane(vec2(2)));
    auto instance=Instance(*plane,1,2);
    auto& map=plane->material.displacementPixels;
    std::fill(map.data.begin(),map.data.end(),255);
    std::vector<uint32_t> slots{0,1};
    instance.triangleMaterialSlots=&slots;
    instance.triangleMaterialSlotCount=slots.size();
    instance.materialSlots={FResolvedRenderMaterial{},*instance.materialOverride};
    instance.materialSlotIdentities={1,2};
    instance.materialOverride.reset();
    instance.modelTransform=glm::scale(glm::mat4(1),vec3(-2,3,.5f));
    FRenderScene scene;
    scene.meshes={instance};
    FRaySceneCache cache;
    const auto& packed=cache.Prepare(scene,true);
    Require(packed.valid && packed.triangleCount==10 && packed.instanceTexels[4].w==10 &&
        packed.instanceTexels[5].w==0,"mixed triangle count or closed flag");
    for (int t=0; t<packed.triangleCount; ++t) {
        auto* v=packed.triangleTexels.data()+10*t;
        uint32_t slot;
        std::memcpy(&slot,&v[6].x,sizeof(slot));
        Require(slot==unsigned(t!=0),"parent slot");
        for (int k=0; k<3; ++k) {
            const auto& a=plane->vertices[plane->indices[3*(t!=0)+k]];
            Require(std::abs(v[k].y*3.f-(t ? .12f : 0.f))<1e-5f,"world displacement");
            Require(glm::length(vec3(v[k+3])-a.normal)<1e-6f && glm::length(v[k+7]-a.tangent)<1e-6f,"baked normal or tangent");
            if (!t) Require(vec3(v[k])==a.position && vec2(v[k].w,v[k+3].w)==a.uv,"plain copy");
        }
    }
    const auto* v=packed.triangleTexels.data()+10;
    const auto& a=plane->vertices[plane->indices[3]];
    const auto& b=plane->vertices[plane->indices[4]];
    Require(glm::length(vec2(v[1].w,v[4].w)-(2.f*a.uv+b.uv)/3.f)<1e-5f,"baked UV");
}

void TotalBudget()
{
    std::unique_ptr<UMesh> sphere(UMesh::GenerateSphere(1,9,6));
    auto item=Instance(*sphere,1,128);
    FDisplacementBake baker;
    baker.Begin();
    for (unsigned i=1; i<=3; ++i) {
        item.componentIdentity=item.objectIdentity=i;
        item.materialOverride->displacementCenter=.1f*i;
        auto* recipe=baker.Resolve(item);
        Require(recipe && recipe->level==(i<=2 ? 64 : 1),"total cap");
    }
    baker.End();
    baker.Begin();
    Require(baker.Resolve(item)->level==64,"released budget");
    baker.End();
}

void Degenerate()
{
    const float nan=std::numeric_limits<float>::quiet_NaN();
    const vec3 positions[]={{0,0,0},{1,0,0},{0,1,0},{nan,1,0}};
    const uint32_t indices[]={0,1,3, 0,1,2, 0,3,2, 3,1,2};
    BVH b;
    b.BuildSAH(positions,indices,4);
    Require(b.nodes.size()==1 && b.triIndices==std::vector<uint32_t>{1},"NaN primitive");
    vec3 bounds[]={{nan,0,0},{INFINITY,0,0},{FLT_MAX,0,0},{0,0,0},{-FLT_MAX,0,0}};
    b.BuildSAHFromBounds(bounds,bounds,5,2);
    std::sort(b.triIndices.begin(),b.triIndices.end());
    Require(b.triIndices==std::vector<uint32_t>{2,3,4},"non-finite bounds");
    b.BuildSAHFromBounds(bounds,bounds,2);
    Require(b.nodes.empty() && b.triIndices.empty(),"invalid-only tree");

    std::unique_ptr<UMesh> mesh(UMesh::GeneratePlane(vec2(1)));
    auto a=Instance(*mesh,1,4);
    a.modelTransform=glm::scale(glm::mat4(1),vec3(1,0,1));
    FDisplacementBake baker;
    baker.Begin();
    Require(!baker.Resolve(a),"singular recipe");
    FRenderScene scene;
    scene.meshes={a};
    FRaySceneCache cache;
    const auto& packed=cache.Prepare(scene,true);
    Require(packed.valid && !packed.instanceCount && packed.triangleTexels.empty() &&
        !cache.Stats().displacementBakes,"singular bake");
    scene.meshes.push_back(Instance(*mesh,2));
    cache.Prepare(scene,true);
    Require(packed.valid && packed.instanceCount==1 && cache.Stats().displacementBakes==1,"valid neighbour");
    std::unique_ptr<UMesh> bad(UMesh::GeneratePlane(vec2(1)));
    scene.meshes.push_back(Instance(*bad,3));
    scene.meshes.push_back(Instance(*bad,4));
    cache.Prepare(scene,true);
    Require(packed.instanceCount==3,"before corrupt revision");
    auto& x=bad->vertices[bad->indices[1]].position.x;
    const float saved=x;
    x=nan;
    bad->MarkGeometryDirty();
    for (int i=0;i<2;++i) {
        cache.Prepare(scene,true);
        Require(packed.valid && packed.instanceCount==1 && cache.Stats().residentBLAS==1 &&
                packed.warnings.size()==1 && packed.warnings[0].find("non-finite")!=std::string::npos,
                "one warning per bad mesh, healthy neighbour still traced");
    }
    x=saved;
    bad->MarkGeometryDirty();
    cache.Prepare(scene,true);
    Require(packed.valid && packed.instanceCount==3 && packed.warnings.empty(),"recovered geometry");

    auto overflow=Instance(*mesh,5);
    overflow.componentIdentity=0;
    overflow.materialOverride->displacementCenter=-2.f;
    overflow.materialOverride->displacementMagnitude=FLT_MAX;
    auto valid=Instance(*mesh,6);
    valid.componentIdentity=0;
    scene.meshes={valid,overflow,valid,overflow};
    cache.Prepare(scene,true);
    Require(packed.valid && packed.instanceCount==2 && packed.warnings.size()==1 &&
            cache.Stats().residentBLAS==1,"bake overflow must skip only its recipe");
    const auto attempts=cache.Stats().displacementBakes;
    std::reverse(scene.meshes.begin(),scene.meshes.end());
    cache.Prepare(scene,true);
    Require(packed.instanceCount==2 && packed.warnings.size()==1 &&
            cache.Stats().displacementBakes==attempts,"bake rejection must be cached and order independent");
    mesh->MarkGeometryDirty();
    cache.Prepare(scene,true);
    Require(packed.instanceCount==2 && cache.Stats().displacementBakes==attempts+2,
            "new geometry retries failed bake once");
    scene.meshes[0].materialOverride->displacementMagnitude=.4f;
    cache.Prepare(scene,true);
    Require(packed.instanceCount==3,"corrected bake key recovers independently");
    for (const auto& t : packed.triangleTexels)
        for (int i=0; i<4; ++i) Require(std::isfinite(t[i]),"non-finite bake");
}

void ExtractionOrder()
{
    std::unique_ptr<UMesh> mesh(UMesh::GenerateCube(vec3(1)));
    auto a=Instance(*mesh,1,4), b=a, earlier=a;
    b.componentIdentity=2;
    earlier.componentIdentity=3;
    b.modelTransform=glm::scale(glm::mat4(1),vec3(2));
    earlier.modelTransform=glm::scale(glm::mat4(1),vec3(3));
    FRenderScene scene;
    FRaySceneCache cache;
    auto check=[&](int bakes) {
        unsigned id=0;
        for (auto& item : scene.meshes) item.objectIdentity=++id;
        const auto& p=cache.Prepare(scene,true);
        const auto& s=cache.Stats();
        Require(p.valid && !s.displacementBakePreviews && s.displacementBakes==bakes &&
                s.blasBuilds==bakes && !s.blasRebuilds,"order changed bake");
    };
    scene.meshes={a,b};
    check(2);
    scene.meshes={earlier,a,b};
    check(3); check(3);
    scene.meshes={a,b};
    check(3); check(3);
    scene.meshes[1].modelTransform=a.modelTransform;
    check(3);
    // A real edit must still preview if the edited component changes index.
    scene.meshes={earlier,a,b};
    cache.Prepare(scene,true);
    Require(cache.Stats().displacementBakePreviews==1,"lost preview on reordering");
}

void Reuse()
{
    std::unique_ptr<UMesh> cube(UMesh::GenerateCube(vec3(1)));
    FRenderScene scene;
    auto a=Instance(*cube,1,4), b=a;
    b.componentIdentity=b.objectIdentity=2;
    scene.meshes={a,b};
    FRaySceneCache cache;
    const auto& s=cache.Stats();
    const auto prepare=[&]() -> const FPackedRayScene& {
        const auto& p=cache.Prepare(scene,true);
        Require(p.valid,"invalid cache");
        return p;
    };
    const auto& p=prepare();
    Require(s.blasBuilds==1 && s.displacementBakes==1 && s.residentBLAS==1 && s.tlasBuilds==1,"first bake");
    const auto full=s.residentBakedTriangles;
    auto& transform=scene.meshes[1].modelTransform;
    transform=glm::rotate(glm::translate(transform,vec3(2,0,0)),43.f,vec3(0,1,0));
    prepare();
    Require(p.instancesChanged && !p.blasChanged && !p.materialsChanged &&
        s.blasReuses==1 && s.tlasBuilds==2 && s.displacementBakes==1,"transform reuse");
    cube->material.baseColor.x=.123f;
    cube->material.MarkRuntimeDirty();
    for (auto& item : scene.meshes) item.materialOverride=ResolveRenderMaterial(cube->material);
    prepare();
    Require(p.materialsChanged && !p.instancesChanged && !p.blasChanged &&
        s.displacementBakes==1 && !s.displacementBakePreviews,"base colour");
    auto change=[&] {
        for (auto& item : scene.meshes) item.materialOverride->displacementMagnitude+=.01f;
        prepare();
    };
    change();
    Require(s.displacementBakePreviews==1 && s.blasReleases==1 && s.residentBakedTriangles==12,"first preview");
    prepare();
    Require(s.displacementBakes==2 && s.blasReleases==2 && s.residentBakedTriangles==full,"full after preview");
    for (int i=0; i<5; ++i) change();
    Require(s.displacementBakePreviews==6 && s.displacementBakes==2,"continuous drag");
    prepare();
    transform=glm::scale(transform,vec3(2));
    prepare();
    Require(s.residentBLAS==2 && s.displacementBakePreviews==7 && s.residentBakedTriangles==full+12,"scale preview");
    prepare();
    Require(s.residentBakedTriangles==2*full && s.displacementBakes==4,"scale bake");
    cube->MarkGeometryDirty();
    prepare();
    Require(s.blasRebuilds==2 && s.displacementBakes==6,"geometry revision");
    const auto before=s;
    prepare();
    Require(!p.blasChanged && !p.instancesChanged && !p.materialsChanged && s.blasReuses==before.blasReuses+2 &&
        s.tlasBuilds==before.tlasBuilds && s.displacementBakes==before.displacementBakes,"steady scene");
    scene.meshes[1].materialOverride->displacementCenter=.1f;
    prepare();
    Require(s.displacementBakePreviews==8,"center");
    cube->material.displacementPixels.data[0]^=255;
    cube->material.MarkRuntimeDirty();
    prepare();
    Require(s.displacementBakePreviews==10,"height revision");
    scene.meshes.clear();
    prepare();
    Require(!s.residentBLAS && !s.residentBakedTriangles && !s.residentBLASBytes,"release");
    std::unique_ptr<UMesh> sphere(UMesh::GenerateSphere(1,12,8));
    scene.meshes={Instance(*sphere,1,64)};
    scene.meshes[0].uvTiling=vec2(16);
    prepare();
    Require(s.displacementBakeReductions==1 && s.residentBakedTriangles<=262144 &&
        p.warnings.size()==1 && p.warnings[0].find("ray memory cap")!=std::string::npos,"cap warning");
    prepare();
    Require(s.displacementBakeReductions==1 && p.warnings.size()==1 && !p.blasChanged,"cap reuse");
    FRaySceneCache gl(ERHIBackend::OpenGL);
    Require(gl.Prepare(scene,true).triangleCount==sphere->triangleCount() && !gl.Stats().displacementBakes,"GL base mesh");
}

template<class Leaf>
void Walk(const URay& ray,const std::vector<glm::vec4>& nodes,const std::vector<float>& order,
          int root,int start,float& distance,Leaf leaf)
{
    int stack[64]={0},sp=1;
    while (sp) {
        int n=(root+stack[--sp])*2;
        auto a=nodes.at(n), b=nodes.at(n+1);
        float lo=0, hi=distance;
        for (int i=0; i<3; ++i) {
            const float inv=1.f/ray.direction[i];
            const float x=(a[i]-ray.origin[i])*inv, y=(b[i]-ray.origin[i])*inv;
            lo=std::max(lo,std::min(x,y));
            hi=std::min(hi,std::max(x,y));
        }
        if (lo>hi) continue;
        if (b.w>0) {
            for (int j=0; j<int(b.w); ++j) leaf(int(order.at(start+int(a.w)+j)));
        } else {
            Require(sp<=62,"packed stack");
            stack[sp++]=int(a.w); stack[sp++]=-int(b.w);
        }
    }
}

void Packed()
{
    std::unique_ptr<UMesh> cube(UMesh::GenerateCube(vec3(.25f))), plane(UMesh::GeneratePlane(vec2(.5f)));
    auto a=Instance(*cube,1), b=Instance(*plane,2), c=Instance(*plane,3,1);
    FRenderScene scene;
    for (int i=0; i<1000; ++i) {
        auto item=i%3==0 ? a : i%3==1 ? b : c;
        item.objectIdentity=i+1;
        item.modelTransform=glm::rotate(glm::translate(glm::mat4(1),V()*10.f),R()*180.f,vec3(0,1,0));
        scene.meshes.push_back(item);
    }
    FRaySceneCache cache;
    const auto& p=cache.Prepare(scene,true);
    Require(p.valid && p.tlasDepth<=28 && cache.Stats().residentBLAS==3 && cache.Stats().displacementBakes==1,"packed keys");
    int hits=0;
    for (int i=0; i<2000; ++i) {
        URay ray(glm::normalize(V())*25.f,V());
        ray.direction=glm::normalize(V()*9.f-ray.origin);
        auto trace=[&](bool brute) {
            float closest=FLT_MAX;
            auto instance=[&](int j) {
                const auto* record=p.instanceTexels.data()+7*j;
                const auto offsets=record[4];
                URay local;
                for (int k=0; k<3; ++k) {
                    local.origin[k]=glm::dot(vec3(record[k]),ray.origin)+record[k].w;
                    local.direction[k]=glm::dot(vec3(record[k]),ray.direction);
                }
                auto triangle=[&](int t) {
                    const auto* v=p.triangleTexels.data()+10*(int(offsets.y)+t);
                    float x,u,w;
                    if (BVH::RayTriangle(local.origin,local.direction,vec3(v[0]),vec3(v[1]),vec3(v[2]),x,u,w))
                        closest=std::min(closest,x);
                };
                if (brute) for (int t=0; t<int(offsets.w); ++t) triangle(t);
                else Walk(local,p.blasNodeTexels,p.blasTriangleIndices,int(offsets.x),int(offsets.z),closest,triangle);
            };
            if (brute) for (int j=0; j<1000; ++j) instance(j);
            else Walk(ray,p.tlasNodeTexels,p.tlasInstanceIndices,0,0,closest,instance);
            return closest;
        };
        const auto x=trace(false);
        Require(x==trace(true),"packed mismatch");
        hits+=x<FLT_MAX;
    }
    Require(hits>0,"packed no hits");
    std::printf("packed 1000 instances x 2000 rays matched, hits=%d\n",hits);
}
}

int main()
{
    try {
        for (auto* m : {UMesh::GenerateCube(vec3(1)),UMesh::GenerateSphere(1,32,16),UMesh::GeneratePlane(vec2(2))}) {
            std::unique_ptr<UMesh> mesh(m);
            Check(mesh->vertices,mesh->indices);
        }
        UMesh soup;
        for (int t=0; t<5000; ++t) {
            auto a=V(), b=a+V()*.12f, c=a+V()*.12f;
            if (!(t%17)) c=b;
            if (!(t%7)) b.x=c.x=a.x;
            for (auto p : {a,b,c}) {
                soup.indices.push_back(uint32_t(soup.vertices.size()));
                soup.vertices.emplace_back(p,vec3(0,1,0),vec2(0));
            }
        }
        Check(soup.vertices,soup.indices,&soup);
        std::unique_ptr<UMesh> sphere(UMesh::GenerateSphere(1,6,4));
        auto instance=Instance(*sphere,1,32);
        FDisplacementBake baker;
        baker.Begin();
        auto recipe=*baker.Resolve(instance);
        recipe.level=8;
        const auto baked=baker.Bake(instance,recipe);
        Check(baked.vertices,baked.indices);
        Packed();
        Shape();
        MixedSlots();
        TotalBudget();
        Degenerate();
        ExtractionOrder();
        Reuse();
        std::puts("RayBVHTest PASS");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr,"RayBVHTest FAIL %s\n",e.what());
        return 1;
    }
}
