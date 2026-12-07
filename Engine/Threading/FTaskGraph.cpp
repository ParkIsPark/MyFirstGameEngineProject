#include "FTaskGraph.h"
#include "ThreadPool.h"
#include <algorithm>
#include <cassert>
#include <thread>
#include <unordered_set>
#include <utility>

FTaskGraph& FTaskGraph::Get() { static FTaskGraph graph; return graph; }
FTaskGraph::~FTaskGraph() { Shutdown(); }
void FTaskGraph::Startup(int workers) { if (!workers_) workers_ = std::make_unique<ThreadPool>(workers); }
void FTaskGraph::Shutdown() { workers_.reset(); }
FTask* FTaskGraph::CreateTask(std::function<void()> work, ENamedThread thread, const void* frameOwner) {
    auto task = std::make_unique<FTask>(); task->Work = std::move(work); task->Thread = thread; task->FrameOwner = frameOwner;
    FTask* result = task.get(); tasks_.push_back(std::move(task)); return result;
}
void FTaskGraph::AddPrerequisite(FTask* task, FTask* prereq) {
    if (!task || !prereq) return;
    if (task->FrameOwner != prereq->FrameOwner) {
        assert(task->FrameOwner == prereq->FrameOwner && "Prerequisite tasks must share a frame owner");
        return;
    }
    if (prereq->bDone) return;
    ++task->RemainingPrereqs; prereq->Subsequents.push_back(task);
}
void FTaskGraph::QueueReady(FTask* task) {
    if (task->Dispatched && !task->Queued && !task->bDone && task->RemainingPrereqs == 0) {
        task->Queued = true; gameQueue_.push_back(task);
    }
}
void FTaskGraph::Dispatch(FTask* task) { if (task) { task->Dispatched = true; QueueReady(task); } }
void FTaskGraph::WaitUntilTasksComplete(const std::vector<FTask*>& tasks) {
    std::unordered_set<const void*> owners;
    for (FTask* task : tasks) if (task) owners.insert(task->FrameOwner);
    for (;;) {
        bool done = true;
        for (auto* task : tasks) if (task && !task->bDone) { done = false; break; }
        if (done) return;
        auto ready = std::find_if(gameQueue_.begin(), gameQueue_.end(), [&](FTask* task) {
            return owners.count(task->FrameOwner) != 0;
        });
        assert(ready != gameQueue_.end());
        if (ready == gameQueue_.end()) return;
        FTask* task = *ready; gameQueue_.erase(ready);
        task->Work(); task->bDone = true;
        for (FTask* next : task->Subsequents) { --next->RemainingPrereqs; QueueReady(next); }
    }
}
void FTaskGraph::ReleaseFrameTasks(const std::vector<FTask*>& tasks) {
    if (tasks.empty()) return;
    const std::unordered_set<FTask*> ownedTasks(tasks.begin(), tasks.end());
    const auto owned = [&](FTask* task) {
        return ownedTasks.count(task) != 0;
    };
    gameQueue_.erase(std::remove_if(gameQueue_.begin(), gameQueue_.end(), owned), gameQueue_.end());
    tasks_.erase(std::remove_if(tasks_.begin(), tasks_.end(),
        [&](const std::unique_ptr<FTask>& task) { return owned(task.get()); }), tasks_.end());
}
void FTaskGraph::ReleaseFrameTasks() {
    std::vector<FTask*> unowned;
    for (const auto& task : tasks_) if (!task->FrameOwner) unowned.push_back(task.get());
    ReleaseFrameTasks(unowned);
}
