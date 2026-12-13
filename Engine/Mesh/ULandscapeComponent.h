#pragma once
#include "UMeshComponent.h"
#include <memory>
#include <vector>

class ULandscapeComponent : public UMeshComponent {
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
    int NumX=8, NumZ=8;
    float Spacing=1.f, HeightScale=1.f;
    int SamplesPerSpan=8;
    std::vector<float> Heights=std::vector<float>(64,0.f);
    int SelectedX=0, SelectedZ=0;
private:
    std::shared_ptr<UMesh> ownedMesh_;
};
void RegisterLandscapeComponentType();
