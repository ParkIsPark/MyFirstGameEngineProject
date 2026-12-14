#pragma once
#include "AActor.h"
#include "Reflection/FClassInfo.h"
class ARotatingCube : public AActor {
public:
    ARotatingCube();
    const char* TypeName() const override { return "RotatingCube"; }
    void BeginPlay() override;
    void EndPlay() override;
    void Tick(float dt) override;
    static FClassInfo* StaticClassInfo();
    float Speed = 45.f;
    glm::vec3 Axis = {0.f, 1.f, 0.f};
private:
    std::shared_ptr<class UCanvasPanel> hud_;
};
