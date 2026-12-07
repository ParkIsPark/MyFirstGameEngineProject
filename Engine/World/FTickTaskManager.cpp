#include "FTickTaskManager.h"
#include "../Threading/FTaskGraph.h"
#include "../Render/RenderingThread.h"
#include "../Script/UScriptComponent.h"
#include <algorithm>
#include <cassert>
#include <iostream>

FTickFunction::~FTickFunction() {
    UnRegisterTickFunction();
    while (!Dependents.empty()) Dependents.back()->RemovePrerequisite(this);
    while (!Prerequisites.empty()) RemovePrerequisite(Prerequisites.back());
}
void FTickFunction::UnRegisterTickFunction() { assert(IsInGameThread()); if (Manager) Manager->RemoveTickFunction(this); }
bool FTickFunction::IsTickFunctionRegistered() const { return Manager != nullptr; }
void FTickFunction::SetTickFunctionEnable(bool enabled) { assert(IsInGameThread()); bEnabled = enabled; }
bool FTickFunction::IsTickFunctionEnabled() const { return bEnabled; }
void FTickFunction::AddPrerequisite(FTickFunction* other) {
    assert(IsInGameThread());
    if (!other || std::find(Prerequisites.begin(), Prerequisites.end(), other) != Prerequisites.end()) return;
    Prerequisites.push_back(other); other->Dependents.push_back(this);
}
void FTickFunction::RemovePrerequisite(FTickFunction* other) {
    assert(IsInGameThread());
    if (!other) return;
    Prerequisites.erase(std::remove(Prerequisites.begin(), Prerequisites.end(), other), Prerequisites.end());
    auto& reverse = other->Dependents;
    reverse.erase(std::remove(reverse.begin(), reverse.end(), this), reverse.end());
}
FTickTaskManager::~FTickTaskManager() {
    EndFrame();
    while (!Functions.empty()) RemoveTickFunction(Functions.back());
}
void FTickTaskManager::AddTickFunction(FTickFunction* function) {
    assert(IsInGameThread());
    if (!function || function->Manager == this || !function->bCanEverTick) return;
    function->UnRegisterTickFunction(); function->Manager = this;
    function->bEnabled = function->bStartWithTickEnabled; function->AccumulatedTime = 0.f;
    function->visitedFrame = function->queuedFrame = 0;
    Functions.push_back(function);
}
void FTickTaskManager::RemoveTickFunction(FTickFunction* function) {
    assert(IsInGameThread());
    if (!function || function->Manager != this) return;
    Functions.erase(std::remove(Functions.begin(), Functions.end(), function), Functions.end());
    auto found = FrameTicks.find(function);
    if (found != FrameTicks.end()) {
        std::lock_guard<std::mutex> lock(found->second->WorkerMutex);
        found->second->Function = nullptr;
    }
    while (!function->Dependents.empty()) function->Dependents.back()->RemovePrerequisite(function);
    while (!function->Prerequisites.empty()) function->RemovePrerequisite(function->Prerequisites.back());
    function->Manager = nullptr; function->FrameTask = nullptr;
}
void FTickTaskManager::StartFrame(float delta, ELevelTick tickType, bool paused) {
    EndFrame(); ++FrameNumber; FrameTickType = tickType; AnyTicks = 0; WorkerJobs = 0; DuringWork.clear();
    for (FTickFunction* function : Functions) {
        function->FrameTask = nullptr;
        if (!function->bEnabled || (paused && !function->bTickEvenWhenPaused)) continue;
        function->AccumulatedTime += delta;
        if (function->TickInterval > 0.f && function->AccumulatedTime + 1.e-6f < function->TickInterval) continue;
        FrameTicks.emplace(function, std::make_shared<FQueuedTick>(function, function->AccumulatedTime));
        function->AccumulatedTime = 0.f;
    }
    auto& graph = FTaskGraph::Get();
    std::function<void(FTickFunction*)> visit = [&](FTickFunction* function) {
        if (function->queuedFrame == FrameNumber) return;
        function->visitedFrame = FrameNumber;
        ETickingGroup actual = function->TickGroup;
        std::vector<FTask*> prerequisites;
        for (FTickFunction* prerequisite : function->Prerequisites) {
            if (FrameTicks.find(prerequisite) == FrameTicks.end()) continue;
            if (prerequisite->visitedFrame == FrameNumber && prerequisite->queuedFrame != FrameNumber) {
                std::cerr << "[Tick] prerequisite cycle; dropping edge\n"; continue;
            }
            visit(prerequisite);
            if (prerequisite->ActualTickGroup > actual) actual = prerequisite->ActualTickGroup;
            prerequisites.push_back(prerequisite->FrameTask);
        }
        if (actual != function->TickGroup && (actual == TG_StartPhysics || actual == TG_EndPhysics)) {
            actual = static_cast<ETickingGroup>(static_cast<int>(actual) + 1);
            std::clog << "[Tick] demoted past physics boundary\n";
        }
        function->ActualTickGroup = actual;
        auto queued = FrameTicks.at(function);
        if (auto* component = dynamic_cast<FActorComponentTickFunction*>(function)) {
            if (dynamic_cast<UScriptComponent*>(component->Target)) {
                function->bRunOnAnyThread = false;
                assert(!function->bRunOnAnyThread);
            }
        }
        const bool anyThread = function->bRunOnAnyThread;
        queued->Task = graph.CreateTask([this, queued, anyThread] {
            if (anyThread) {
                ++WorkerJobs;
                std::lock_guard<std::mutex> lock(queued->WorkerMutex);
                if (ContinueGroup && queued->Function && queued->Function->bEnabled) {
                    queued->Function->ExecuteTick(queued->DeltaTime, FrameTickType);
                    ++AnyTicks;
                }
            } else if (ContinueGroup && queued->Function && queued->Function->bEnabled) {
                const auto start = FClock::now();
                queued->Function->ExecuteTick(queued->DeltaTime, FrameTickType);
                const auto end = FClock::now();
                if (CurrentGroup == TG_DuringPhysics) DuringWork.emplace_back(start, end);
                if (AfterTick && *AfterTick && !(*AfterTick)()) ContinueGroup = false;
            }
        }, anyThread ? ENamedThread::AnyThread : ENamedThread::GameThread, this);
        FrameTasks.push_back(queued->Task);
        function->FrameTask = queued->Task;
        for (FTask* p : prerequisites) graph.AddPrerequisite(queued->Task, p);
        Groups[actual].push_back(queued); function->queuedFrame = FrameNumber;
    };
    for (FTickFunction* function : Functions) if (FrameTicks.count(function)) visit(function);
}
void FTickTaskManager::RunTickGroup(ETickingGroup group, const std::function<bool()>& afterTick) {
    auto& graph = FTaskGraph::Get(); ContinueGroup = true; AfterTick = &afterTick; CurrentGroup = group;
    struct FAfterTickGuard {
        const std::function<bool()>*& Slot;
        ~FAfterTickGuard() { Slot = nullptr; }
    } guard{AfterTick};
    std::vector<FTask*> tasks;
    for (const auto& queued : Groups[group]) { tasks.push_back(queued->Task); graph.Dispatch(queued->Task); }
    graph.WaitUntilTasksComplete(tasks);
}
void FTickTaskManager::EndFrame() {
    ContinueGroup = false;
    FTaskGraph::Get().WaitForDispatchedTasks(FrameTasks);
    for (auto& group : Groups) group.clear();
    FrameTicks.clear();
    FTaskGraph::Get().ReleaseFrameTasks(FrameTasks);
    FrameTasks.clear();
    AfterTick = nullptr;
}
FTask* FTickTaskManager::CreateFrameTask(std::function<void()> work, FTickFunction* dependent) {
    auto& graph = FTaskGraph::Get();
    FTask* task = graph.CreateTask(std::move(work), ENamedThread::AnyThread, this);
    FrameTasks.push_back(task);
    if (dependent && dependent->Manager == this && dependent->FrameTask)
        graph.AddPrerequisite(dependent->FrameTask, task);
    graph.Dispatch(task);
    return task;
}
