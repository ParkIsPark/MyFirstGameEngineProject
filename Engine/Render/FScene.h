#pragma once
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>
class UPrimitiveComponent;
class FPrimitiveSceneProxy;
class FScene {
public:
    ~FScene();
    void AddPrimitive(UPrimitiveComponent* component);
    void RemovePrimitive(UPrimitiveComponent* component);
    void UpdatePrimitiveTransform(UPrimitiveComponent* component);
    void RecreatePrimitive(UPrimitiveComponent* component);
    struct FStats { uint64_t adds = 0, removes = 0, transformUpdates = 0, renderStateRecreates = 0; };
    const FStats& Stats() const { return stats_; }
    std::vector<FPrimitiveSceneProxy*> Proxies;
    std::vector<glm::mat4> PrimitiveTransforms, PrevPrimitiveTransforms;
    std::vector<glm::mat3> NormalTransforms;
private:
    FStats stats_;
};
