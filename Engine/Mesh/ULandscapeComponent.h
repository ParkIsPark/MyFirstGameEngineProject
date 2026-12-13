#pragma once
#include "UMeshComponent.h"
#include <memory>
#include <vector>

class ULandscapeComponent : public UMeshComponent {
public:
    ULandscapeComponent();
    ULandscapeComponent(const ULandscapeComponent& other);
    ~ULandscapeComponent() override;
    std::string_view TypeName() const override { return "LandscapeComponent"; }
    void Serialize(FArchive& ar) override;
    void Rebuild();
    void Resize(int nx, int nz);
    void SetHeight(int x, int z, float height);
    int NumX=8, NumZ=8;
    float Spacing=1.f, HeightScale=1.f;
    int SamplesPerSpan=8;
    std::vector<float> Heights=std::vector<float>(64,0.f);
    int SelectedX=0, SelectedZ=0;
private:
    std::unique_ptr<UMesh> ownedMesh_;
};
void RegisterLandscapeComponentType();
