#pragma once
#include "../Core/EngineAPI.h"
#include "UMeshComponent.h"
#include <memory>
#include <vector>

class ENGINE_API ULandscapeComponent : public UMeshComponent {
public:
    explicit ULandscapeComponent(bool deferBuild = false);
    ULandscapeComponent(const ULandscapeComponent& other);
    ~ULandscapeComponent() override;
    std::string_view TypeName() const override { return "LandscapeComponent"; }
    void Serialize(FArchive& ar) override;
    void Rebuild();
    void Resize(int nx, int nz);
    void SetHeight(int x, int z, float height);
    void ResizeFromReference(int nx, int nz, int refX, int refZ, const std::vector<float>& heights);
    void ClampSelection();
    // Undo snapshots retain no mesh ownership; a matching live revision can be reused.
    void MakeUndoSnapshot();
    void RestoreUndoSnapshot(ULandscapeComponent* active = nullptr, bool preserveActive = false);
    void ShareMeshFrom(const ULandscapeComponent& other);
    std::size_t LastUpdatedVertexCount() const { return lastUpdatedVertexCount_; }
    std::weak_ptr<UMesh> SnapshotMesh() const { return snapshotMesh_; }
    bool IsUndoSnapshot() const { return isUndoSnapshot_; }
    void InvalidateUndoSnapshotMesh() { if(isUndoSnapshot_) { snapshotMesh_.reset(); snapshotRevision_=0; } }
    int NumX=8, NumZ=8;
    float Spacing=1.f, HeightScale=1.f;
    int SamplesPerSpan=8;
    std::vector<float> Heights=std::vector<float>(64,0.f);
    int SelectedX=0, SelectedZ=0;
private:
    std::shared_ptr<UMesh> ownedMesh_;
    std::weak_ptr<UMesh> snapshotMesh_;
    std::uint64_t snapshotRevision_ = 0;
    bool isUndoSnapshot_ = false;
    std::size_t lastUpdatedVertexCount_ = 0;
};
void RegisterLandscapeComponentType();
