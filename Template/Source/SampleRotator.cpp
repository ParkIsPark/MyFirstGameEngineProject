#include "SampleRotator.h"
#include "Reflection/ReflectMacros.h"
#include "UMesh.h"
#include "UMeshComponent.h"
ARotatingCube::ARotatingCube() {
    auto* m = CreateDefaultSubobject<UMeshComponent>("Visual");
    m->meshRef = "/Engine/BasicShapes/Cube.mesh";
    m->mesh = UMesh::Resolve(m->meshRef);
    SetMesh(m);
    PrimaryActorTick.bCanEverTick = true;
}
void ARotatingCube::Tick(float dt) { SetActorRotation(GetActorRotation() + Axis * (Speed * dt)); }
REFLECT_BEGIN(ARotatingCube, AActor, "RotatingCube")
    PROP(Speed, PF_Editable | PF_Saved)
    PROP(Axis, PF_Editable | PF_Saved)
REFLECT_END()
