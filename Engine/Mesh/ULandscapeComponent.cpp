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
Vertex SurfaceVertex(const Sample& x, const Sample& z, int sx, int sz, int width, int depth,
                     int numX, const std::vector<float>& heights, float spacing, float scale) {
    float h=0, du=0, dw=0;
    for(int b=0;b<4;++b) for(int a=0;a<4;++a) {
        float H=heights[(z.first+b)*numX+x.first+a];
        h+=x.b[a]*z.b[b]*H; du+=x.d[a]*z.b[b]*H; dw+=x.b[a]*z.d[b]*H;
    }
    glm::vec3 normal=glm::normalize(glm::vec3(-scale*du/(x.derivative*spacing),1.f,-scale*dw/(z.derivative*spacing)));
    return Vertex(glm::vec3(x.coordinate*spacing,scale*h,z.coordinate*spacing),normal,
                  glm::vec2(float(sx)/(width-1),float(sz)/(depth-1)));
}
}
ULandscapeComponent::ULandscapeComponent(bool deferBuild) {
    if (!deferBuild) { ownedMesh_=std::make_shared<UMesh>(); mesh=ownedMesh_.get(); Rebuild(); }
}
ULandscapeComponent::ULandscapeComponent(const ULandscapeComponent& o)
    : UMeshComponent(o), NumX(o.NumX), NumZ(o.NumZ), Spacing(o.Spacing), HeightScale(o.HeightScale),
      SamplesPerSpan(o.SamplesPerSpan), Heights(o.Heights), SelectedX(o.SelectedX), SelectedZ(o.SelectedZ),
      ownedMesh_(o.ownedMesh_), snapshotMesh_(o.snapshotMesh_), snapshotRevision_(o.snapshotRevision_), isUndoSnapshot_(o.isUndoSnapshot_) { mesh=ownedMesh_.get(); }
void ULandscapeComponent::ClampSelection() { SelectedX=std::clamp(SelectedX,0,std::max(0,NumX-1)); SelectedZ=std::clamp(SelectedZ,0,std::max(0,NumZ-1)); }
ULandscapeComponent::~ULandscapeComponent() = default;
void ULandscapeComponent::MakeUndoSnapshot() {
    snapshotMesh_=ownedMesh_; snapshotRevision_=mesh ? mesh->GeometryRevision() : 0;
    isUndoSnapshot_=true; mesh=nullptr; ownedMesh_.reset();
}
void ULandscapeComponent::ShareMeshFrom(const ULandscapeComponent& other) {
    if (other.ownedMesh_ && NumX == other.NumX && NumZ == other.NumZ && SamplesPerSpan == other.SamplesPerSpan &&
        Spacing == other.Spacing && HeightScale == other.HeightScale && Heights == other.Heights) {
        ownedMesh_ = other.ownedMesh_; mesh = ownedMesh_.get(); MarkRenderStateDirty();
        isUndoSnapshot_ = false; snapshotMesh_.reset();
    }
}
void ULandscapeComponent::RestoreUndoSnapshot(ULandscapeComponent* active, bool preserveActive) {
    if (!isUndoSnapshot_) return;
    auto candidate=snapshotMesh_.lock();
    isUndoSnapshot_=false; snapshotMesh_.reset();
    if (candidate && candidate->GeometryRevision()==snapshotRevision_) {
        ownedMesh_=std::move(candidate); mesh=ownedMesh_.get(); MarkRenderStateDirty();
    } else {
        candidate.reset();
        int changed=-1, count=0;
        const bool compatible=active && active->ownedMesh_ &&
            NumX==active->NumX && NumZ==active->NumZ && SamplesPerSpan==active->SamplesPerSpan &&
            Spacing==active->Spacing && HeightScale==active->HeightScale && Heights.size()==active->Heights.size();
        if (compatible) for(size_t i=0;i<Heights.size();++i) if(Heights[i]!=active->Heights[i]) { changed=int(i); if(++count>1) break; }
        if(compatible && count==0) { ownedMesh_=active->ownedMesh_; mesh=ownedMesh_.get(); MarkRenderStateDirty(); }
        else if(compatible && count==1) {
            const float target=Heights[changed]; Heights[changed]=active->Heights[changed];
            if(preserveActive) ownedMesh_=UMesh::CloneFinalizedGeometry(*active->ownedMesh_);
            else if(active->ownedMesh_.use_count()==1) { ownedMesh_=std::move(active->ownedMesh_); active->mesh=nullptr; }
            else ownedMesh_=active->ownedMesh_;
            mesh=ownedMesh_.get();
            SetHeight(changed%NumX,changed/NumX,target);
        } else { ownedMesh_.reset(); mesh=nullptr; Rebuild(); }
    }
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
    for(int z=0;z<depth;++z) for(int x=0;x<width;++x)
        v.push_back(SurfaceVertex(xs[x],zs[z],x,z,width,depth,NumX,Heights,Spacing,HeightScale));
    lastUpdatedVertexCount_=v.size();
    for(int z=0;z<depth-1;++z) for(int x=0;x<width-1;++x) { unsigned a=z*width+x,b=a+1,c=a+width,d=c+1; indices.insert(indices.end(),{a,c,b,b,c,d}); }
    ownedMesh_->FinalizeGeometryAfterFlush(); MarkRenderStateDirty();
}
void ULandscapeComponent::SetHeight(int x,int z,float h) {
    if(x<0||x>=NumX||z<0||z>=NumZ||!std::isfinite(h)||Heights[z*NumX+x]==h)return;
    Heights[z*NumX+x]=h;
    if (!ownedMesh_ || SamplesPerSpan<1 || SamplesPerSpan>16 || !ownedMesh_->HasValidGeometry()) { Rebuild(); return; }
    auto xs=Samples(NumX,SamplesPerSpan), zs=Samples(NumZ,SamplesPerSpan);
    auto kx=Knots(NumX), kz=Knots(NumZ);
    const int width=int(xs.size()), depth=int(zs.size());
    // The fast path assumes each grid coordinate identifies one vertex.
    for(int i=1;i<width;++i) if(!(xs[i].coordinate*Spacing>xs[i-1].coordinate*Spacing)) { Rebuild(); return; }
    for(int i=1;i<depth;++i) if(!(zs[i].coordinate*Spacing>zs[i-1].coordinate*Spacing)) { Rebuild(); return; }
    if (ownedMesh_->vertices.size()!=size_t(width)*depth) { Rebuild(); return; }
    const bool detach=ownedMesh_.use_count()!=1;
    auto old=ownedMesh_;
    std::shared_ptr<UMesh> replacement;
    if(detach) {
        replacement=UMesh::CloneFinalizedGeometry(*old);
    }
    FlushRenderingCommands();
    if(detach) {
        // The edit flag belongs only to the detached live geometry. Do not
        // leave other actors sharing the source mesh in interactive mode.
        if(old->IsInteractiveEditing()) old->SetInteractiveEditing(false);
        ownedMesh_=std::move(replacement); mesh=ownedMesh_.get();
    }
    auto& vertices=ownedMesh_->vertices;
    const int x0=int(kx[x]*SamplesPerSpan), x1=int(kx[x+4]*SamplesPerSpan);
    const int z0=int(kz[z]*SamplesPerSpan), z1=int(kz[z+4]*SamplesPerSpan);
    lastUpdatedVertexCount_=0;
    for(int j=z0;j<=z1;++j) for(int i=x0;i<=x1;++i) {
        auto& vertex=vertices[size_t(j)*width+i];
        vertex=SurfaceVertex(xs[i],zs[j],i,j,width,depth,NumX,Heights,Spacing,HeightScale);
        const float len=glm::length(vertex.normal);
        glm::vec3 direction=vertex.normal/len;
        glm::vec3 sum(0.f); sum+=direction;
        direction=sum/glm::length(sum);
        vertex.displacementNormal=direction;
        ++lastUpdatedVertexCount_;
    }
    ownedMesh_->MarkUniqueVertexPositionsDirtyAfterFlush(size_t(z0)*width,size_t(z1-z0+1)*width); MarkRenderStateDirty();
}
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
    if (ar.IsLoading() || SelectedX != 0) ar.Field("SelectedX", SelectedX);
    if (ar.IsLoading() || SelectedZ != 0) ar.Field("SelectedZ", SelectedZ);
    std::string data;
    if(!ar.IsLoading()) { std::ostringstream out; out<<std::setprecision(9); for(float h:Heights) out<<h<<' '; data=out.str(); }
    ar.Field("Heights",data);
    if(ar.IsLoading()) { NumX=std::clamp(NumX,4,64); NumZ=std::clamp(NumZ,4,64); Heights.assign(size_t(NumX)*NumZ,0.f); std::istringstream in(data); for(float& h:Heights) { float value; if(!(in>>value)) break; if(std::isfinite(value)) h=value; } meshRef.clear(); mesh=ownedMesh_.get(); ClampSelection(); auto* load=dynamic_cast<FLoadArchive*>(&ar); if (load && load->DeferLandscapeBuild()) MakeUndoSnapshot(); else Rebuild(); }
}
