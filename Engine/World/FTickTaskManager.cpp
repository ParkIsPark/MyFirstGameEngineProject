#include "FTickTaskManager.h"
#include <algorithm>

FTickFunction::~FTickFunction() { UnRegisterTickFunction(); }
void FTickFunction::UnRegisterTickFunction() { if (Manager) Manager->RemoveTickFunction(this); }
bool FTickFunction::IsTickFunctionRegistered() const { return Manager != nullptr; }
void FTickFunction::SetTickFunctionEnable(bool bInEnabled) { bEnabled = bInEnabled; }
bool FTickFunction::IsTickFunctionEnabled() const { return bEnabled; }

FTickTaskManager::~FTickTaskManager()
{
    for (FTickFunction* function : Functions) function->Manager = nullptr;
}

void FTickTaskManager::AddTickFunction(FTickFunction* function)
{
    if (!function || function->Manager == this || !function->bCanEverTick) return;
    function->UnRegisterTickFunction();
    function->Manager = this;
    function->bEnabled = function->bStartWithTickEnabled;
    function->AccumulatedTime = 0.f;
    Functions.push_back(function);
}

void FTickTaskManager::RemoveTickFunction(FTickFunction* function)
{
    if (!function || function->Manager != this) return;
    Functions.erase(std::remove(Functions.begin(), Functions.end(), function), Functions.end());
    for (auto& group : Groups)
        for (auto& queued : group)
            if (queued.Function == function) queued.Function = nullptr;
    function->Manager = nullptr;
}

void FTickTaskManager::StartFrame(float delta, ELevelTick tickType, bool paused)
{
    EndFrame();
    FrameTickType = tickType;
    for (FTickFunction* function : Functions) {
        if (!function->bEnabled || (paused && !function->bTickEvenWhenPaused)) continue;
        function->AccumulatedTime += delta;
        if (function->TickInterval > 0.f && function->AccumulatedTime + 1.e-6f < function->TickInterval) continue;
        Groups[function->TickGroup].push_back({function, function->AccumulatedTime});
        function->AccumulatedTime = 0.f;
    }
}

void FTickTaskManager::RunTickGroup(ETickingGroup group, const std::function<bool()>& afterTick)
{
    for (const auto& queued : Groups[group])
        if (queued.Function && queued.Function->bEnabled) {
            queued.Function->ExecuteTick(queued.DeltaTime, FrameTickType);
            if (afterTick && !afterTick()) break;
        }
}

void FTickTaskManager::EndFrame() { for (auto& group : Groups) group.clear(); }
