#include "SampleRotator.h"
#include "Reflection/ReflectMacros.h"
#include "UMesh.h"
#include "UMeshComponent.h"
#include "UWorld.h"
#include "ScoreSubsystem.h"
ARotatingCube::ARotatingCube() {
    auto* m = CreateDefaultSubobject<UMeshComponent>("Visual");
    m->meshRef = "/Engine/BasicShapes/Cube.mesh";
    m->mesh = UMesh::Resolve(m->meshRef);
    SetMesh(m);
    PrimaryActorTick.bCanEverTick = true;
}
void ARotatingCube::Tick(float dt) {
    float speed = Speed;
    if (auto* world = GetWorld()) if (auto* score = world->GetSubsystem<UScoreSubsystem>()) speed += score->Score * 0.01f;
    SetActorRotation(GetActorRotation() + glm::vec3(Axis.y, Axis.x, Axis.z) * (speed * dt));
}
REFLECT_BEGIN(ARotatingCube, AActor, "RotatingCube")
    PROP(Speed, PF_Editable | PF_Saved)
    PROP(Axis, PF_Editable | PF_Saved)
REFLECT_END()
