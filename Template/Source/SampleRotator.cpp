#include "SampleRotator.h"
#include "../UI/FDemoHUD.h"
#include "../UI/UCanvasPanel.h"
#include "../UI/FWidgetApplication.h"
#include "UWorld.h"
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
void ARotatingCube::BeginPlay() {
    if (auto* app=GetWorld()->WidgetApp()) { hud_=FDemoHUD::Create(); app->AddToViewport(hud_); }
}
void ARotatingCube::EndPlay() {
    if (hud_) { if (auto* app=GetWorld()->WidgetApp()) app->RemoveFromViewport(hud_.get()); hud_.reset(); }
}
void ARotatingCube::Tick(float dt) { SetActorRotation(GetActorRotation() + Axis * (Speed * dt)); }
REFLECT_BEGIN(ARotatingCube, AActor, "RotatingCube")
    PROP(Speed, PF_Editable | PF_Saved)
    PROP(Axis, PF_Editable | PF_Saved)
REFLECT_END()
