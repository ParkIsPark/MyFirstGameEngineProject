#include "ULandscapeComponent.h"
#include "BSplineBasis.h"
#include "UMesh.h"
#include "FArchive.h"
#include "../Render/RenderingThread.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

void RegisterLandscapeComponentType() { FComponentFactory::Register("LandscapeComponent", []()->UActorComponent* { return new ULandscapeComponent(true); }); }
namespace { struct FLandscapeRegistration { FLandscapeRegistration() { RegisterLandscapeComponentType(); } } landscapeRegistration; }
namespace {
std::vector<float> Knots(int count) {
    const int spans=count-3; std::vector<float> k(count+4);
    for (int i=0;i<count+4;++i) k[i]=float(std::max(0,std::min(spans,i-3)));
    return k;
}
struct Sample { int first; std::vector<float> b,d; float coordinate=0.f, derivative=0.f; };
std::vector<Sample> Samples(int count,int samples) {
    const int spans=count-3, total=spans*samples; auto knots=Knots(count); std::vector<Sample> out(total+1);
    for(int i=0;i<=total;++i) { float u=float(i)/samples; int span=BSplineBasis::FindSpan(knots,count,3,u); out[i].first=span-3; BSplineBasis::ComputeBasisDerivs(knots,span,u,3,out[i].b,out[i].d); for(int j=0;j<4;++j) { out[i].coordinate+=(span-3+j)*out[i].b[j]; out[i].derivative+=(span-3+j)*out[i].d[j]; } }
    return out;
}
}
ULandscapeComponent::ULandscapeComponent(bool deferBuild) {
    if (!deferBuild) { ownedMesh_=std::make_shared<UMesh>(); mesh=ownedMesh_.get(); Rebuild(); }
}
ULandscapeComponent::ULandscapeComponent(const ULandscapeComponent& o)
    : UMeshComponent(o), NumX(o.NumX), NumZ(o.NumZ), Spacing(o.Spacing), HeightScale(o.HeightScale),
      SamplesPerSpan(o.SamplesPerSpan), Heights(o.Heights), SelectedX(o.SelectedX), SelectedZ(o.SelectedZ),
      ownedMesh_(o.ownedMesh_) { mesh=ownedMesh_.get(); }
void ULandscapeComponent::ClampSelection() { SelectedX=std::clamp(SelectedX,0,std::max(0,NumX-1)); SelectedZ=std::clamp(SelectedZ,0,std::max(0,NumZ-1)); }
ULandscapeComponent::~ULandscapeComponent() = default;
void ULandscapeComponent::MakeUndoSnapshot() {
    snapshotMesh_=ownedMesh_; snapshotRevision_=mesh ? mesh->GeometryRevision() : 0;
    isUndoSnapshot_=true; mesh=nullptr; ownedMesh_.reset();
}
void ULandscapeComponent::RestoreUndoSnapshot() {
    if (!isUndoSnapshot_) return;
    auto candidate=snapshotMesh_.lock();
    isUndoSnapshot_=false; snapshotMesh_.reset();
    if (candidate && candidate->GeometryRevision()==snapshotRevision_) {
        ownedMesh_=std::move(candidate); mesh=ownedMesh_.get(); MarkRenderStateDirty();
    } else { ownedMesh_.reset(); mesh=nullptr; Rebuild(); }
}

void ULandscapeComponent::Rebuild() {
    NumX=std::clamp(NumX,4,64); NumZ=std::clamp(NumZ,4,64); SamplesPerSpan=std::clamp(SamplesPerSpan,1,16);
    ClampSelection();
    if (!std::isfinite(Spacing) || Spacing<=0.f) Spacing=1.f;
    if (!std::isfinite(HeightScale)) HeightScale=1.f;
    Heights.resize(size_t(NumX)*NumZ,0.f);
    auto xs=Samples(NumX,SamplesPerSpan), zs=Samples(NumZ,SamplesPerSpan);
    const int width=int(xs.size()), depth=int(zs.size());
    if (!ownedMesh_ || ownedMesh_.use_count()!=1) {
        auto replacement=std::make_shared<UMesh>();
        if (ownedMesh_) { replacement->material=ownedMesh_->material; replacement->materials=ownedMesh_->materials; }
        ownedMesh_=std::move(replacement);
    }
    FlushRenderingCommands();
    mesh=ownedMesh_.get();
    auto& v=ownedMesh_->vertices; auto& indices=ownedMesh_->indices;
    v.clear(); indices.clear(); v.reserve(size_t(width)*depth); indices.reserve(size_t(width-1)*(depth-1)*6);
    for(int z=0;z<depth;++z) for(int x=0;x<width;++x) {
        float h=0, du=0, dw=0;
        for(int b=0;b<4;++b) for(int a=0;a<4;++a) {
            float H=Heights[(zs[z].first+b)*NumX+xs[x].first+a];
            h+=xs[x].b[a]*zs[z].b[b]*H; du+=xs[x].d[a]*zs[z].b[b]*H; dw+=xs[x].b[a]*zs[z].d[b]*H;
        }
        float fx=float(x)/(width-1), fz=float(z)/(depth-1);
        glm::vec3 normal=glm::normalize(glm::vec3(-HeightScale*du/(xs[x].derivative*Spacing),1.f,-HeightScale*dw/(zs[z].derivative*Spacing)));
        v.emplace_back(glm::vec3(xs[x].coordinate*Spacing,HeightScale*h,zs[z].coordinate*Spacing),normal,glm::vec2(fx,fz));
    }
    for(int z=0;z<depth-1;++z) for(int x=0;x<width-1;++x) { unsigned a=z*width+x,b=a+1,c=a+width,d=c+1; indices.insert(indices.end(),{a,c,b,b,c,d}); }
    ownedMesh_->FinalizeGeometryAfterFlush(); MarkRenderStateDirty();
}
void ULandscapeComponent::SetHeight(int x,int z,float h) { if(x<0||x>=NumX||z<0||z>=NumZ||!std::isfinite(h)||Heights[z*NumX+x]==h)return; Heights[z*NumX+x]=h; Rebuild(); }
void ULandscapeComponent::Resize(int nx,int nz) {
    nx=std::clamp(nx,4,64); nz=std::clamp(nz,4,64); if(nx==NumX&&nz==NumZ) { ClampSelection(); return; }
    ResizeFromReference(nx,nz,NumX,NumZ,Heights);
}
void ULandscapeComponent::ResizeFromReference(int nx,int nz,int refX,int refZ,const std::vector<float>& source) {
    nx=std::clamp(nx,4,64); nz=std::clamp(nz,4,64);
    std::vector<float> h(size_t(nx)*nz,0.f);
    for(int z=0;z<std::min(nz,refZ);++z) for(int x=0;x<std::min(nx,refX);++x)
        if(size_t(z)*refX+x<source.size()) h[z*nx+x]=source[z*refX+x];
    NumX=nx; NumZ=nz; Heights=std::move(h); ClampSelection(); Rebuild();
}
void ULandscapeComponent::Serialize(FArchive& ar) {
    UMeshComponent::Serialize(ar); ar.Field("NumX",NumX); ar.Field("NumZ",NumZ); ar.Field("Spacing",Spacing); ar.Field("SamplesPerSpan",SamplesPerSpan); ar.Field("HeightScale",HeightScale);
    std::string data;
    if(!ar.IsLoading()) { std::ostringstream out; out<<std::setprecision(9); for(float h:Heights) out<<h<<' '; data=out.str(); }
    ar.Field("Heights",data);
    if(ar.IsLoading()) { NumX=std::clamp(NumX,4,64); NumZ=std::clamp(NumZ,4,64); Heights.assign(size_t(NumX)*NumZ,0.f); std::istringstream in(data); for(float& h:Heights) { float value; if(!(in>>value)) break; if(std::isfinite(value)) h=value; } meshRef.clear(); mesh=ownedMesh_.get(); Rebuild(); }
}
