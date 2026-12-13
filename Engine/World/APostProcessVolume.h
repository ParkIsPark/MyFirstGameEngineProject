#pragma once
#include "AActor.h"
#include "../Render/FRenderQuality.h"

struct FPostProcessVolumeProperties {
    virtual ~FPostProcessVolumeProperties() = default;
    FPostProcessSettings Settings;
    float Priority = 0.f, BlendRadius = 1.f, BlendWeight = 1.f;
    bool bUnbound = false, bEnabled = true;
    void Serialize(FArchive& ar);
};

class APostProcessVolume : public AActor, public FPostProcessVolumeProperties {
public:
    glm::vec3 HalfExtents = glm::vec3(1.f);
    const char* TypeName() const override { return "PostProcessVolume"; }
    void Serialize(FArchive& ar) override;
};

class UPostProcessComponent : public USceneComponent, public FPostProcessVolumeProperties {
public:
    UPostProcessComponent() { bUnbound = true; }
    std::string_view TypeName() const override { return "PostProcessComponent"; }
    void Serialize(FArchive& ar) override;
};

class UWorld;
FPostProcessSettings BlendPostProcessVolumes(const UWorld& world, const glm::vec3& eye, float projectExposure);
void RegisterPostProcessVolumeTypes();
