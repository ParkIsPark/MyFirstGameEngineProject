#include "TickFunction.h"
#include "FTickTaskManager.h"
#include "UWorld.h"
#include "AActor.h"
#include "UActorComponent.h"
#include "../Render/RenderingThread.h"
#include <cassert>

void FTickFunction::RegisterTickFunction(UWorld* world)
{
    assert(IsInGameThread());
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
    if (Target) Target->StartPhysics(delta);
}
void FEndPhysicsTickFunction::ExecuteTick(float, ELevelTick)
{
    if (Target) Target->EndPhysics();
}
