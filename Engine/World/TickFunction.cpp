#include "TickFunction.h"
#include "FTickTaskManager.h"
#include "UWorld.h"
#include "AActor.h"
#include "UActorComponent.h"

void FTickFunction::RegisterTickFunction(UWorld* world)
{
    if (world) world->GetTickTaskManager().AddTickFunction(this);
}

void FActorTickFunction::ExecuteTick(float delta, ELevelTick type)
{
    if (Target) Target->DispatchActorTick(delta * Target->CustomTimeDilation, type, *this);
}
void FActorComponentTickFunction::ExecuteTick(float delta, ELevelTick type)
{
    if (Target && Target->GetOwner()) {
        AActor* actor = Target->GetOwner();
        actor->DispatchComponentTick(*Target, delta * actor->CustomTimeDilation, type, *this);
    }
}
void FStartPhysicsTickFunction::ExecuteTick(float delta, ELevelTick)
{
    if (Target) Target->GetPhysics().Tick(delta, Target->GetScene());
}
