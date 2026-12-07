#include "FTaskGraph.h"
#include "ThreadPool.h"
#include "../Core/FConsoleManager.h"
#include "../Render/RenderingThread.h"
#include <algorithm>
#include <cassert>
#include <thread>
#include <unordered_set>
#include <utility>

FTaskGraph& FTaskGraph::Get() { static FTaskGraph graph; return graph; }
FTaskGraph::~FTaskGraph() { Shutdown(); }
void FTaskGraph::EnsureWorkersLocked(int workers) {
    if (workers_) return;
    (void)IsInGameThread();
    auto* setting = FConsoleManager::Get().RegisterConsoleVariable("t.TaskWorkers", 0, "Task graph worker count (0 = auto)");
    const int configured = setting ? setting->GetInt() : 0;
    const int automatic = (std::max)(1, static_cast<int>(std::thread::hardware_concurrency()) - 2);
    const int count = workers > 0 ? workers : (configured > 0 ? configured : automatic);
    workers_ = std::make_unique<ThreadPool>(count);
}
void FTaskGraph::QueueReadyWorkersLocked() {
    for (const auto& task : tasks_) if (task->Thread == ENamedThread::AnyThread) QueueReady(task.get());
}
void FTaskGraph::Startup(int workers) {
    std::unique_lock<std::mutex> lock(mutex_);
    changed_.wait(lock, [this] { return !shuttingDown_; });
    EnsureWorkersLocked(workers);
    QueueReadyWorkersLocked();
}
void FTaskGraph::Shutdown() {
    std::unique_ptr<ThreadPool> pool;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        changed_.wait(lock, [this] { return !shuttingDown_; });
        shuttingDown_ = true;
        changed_.wait(lock, [this] { return workersInFlight_ == 0; });
        pool = std::move(workers_);
    }
    pool.reset();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        shuttingDown_ = false;
    }
    changed_.notify_all();
}
FTask* FTaskGraph::CreateTask(std::function<void()> work, ENamedThread thread, const void* frameOwner) {
    auto task = std::make_unique<FTask>();
    task->Work = std::move(work); task->Thread = thread; task->FrameOwner = frameOwner;
    FTask* result = task.get();
    std::lock_guard<std::mutex> lock(mutex_); tasks_.push_back(std::move(task));
    return result;
}
void FTaskGraph::AddPrerequisite(FTask* task, FTask* prereq) {
    if (!task || !prereq) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (task->FrameOwner != prereq->FrameOwner) {
        assert(task->FrameOwner == prereq->FrameOwner && "Prerequisite tasks must share a frame owner");
        return;
    }
    if (prereq->bDone) return;
    ++task->RemainingPrereqs; prereq->Subsequents.push_back(task);
}
// Called with mutex_ held.
void FTaskGraph::QueueReady(FTask* task) {
    if (!task->Dispatched || task->Queued || task->bDone || task->RemainingPrereqs != 0) return;
    if (task->Thread == ENamedThread::AnyThread) {
        if (!workers_) return;
        task->Queued = true;
        ++workersInFlight_;
        try { workers_->Submit([this, task] { Execute(task, true); }); }
        catch (...) { --workersInFlight_; task->Queued = false; throw; }
    } else {
        task->Queued = true;
        gameQueue_.push_back(task);
    }
    changed_.notify_all();
}
void FTaskGraph::Dispatch(FTask* task) {
    if (!task) return;
    std::unique_lock<std::mutex> lock(mutex_);
    if (task->Thread == ENamedThread::AnyThread && !workers_) {
        changed_.wait(lock, [this] { return !shuttingDown_; });
        EnsureWorkersLocked(0);
        QueueReadyWorkersLocked();
    }
    task->Dispatched = true; QueueReady(task);
}
void FTaskGraph::Execute(FTask* task, bool worker) {
    std::exception_ptr error;
    try { task->Work(); } catch (...) { error = std::current_exception(); }
    if (worker) ++workerTasksExecuted_;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        task->Error = error;
        task->bDone = true;
        for (FTask* next : task->Subsequents) { --next->RemainingPrereqs; QueueReady(next); }
        if (worker) --workersInFlight_;
    }
    changed_.notify_all();
}
void FTaskGraph::WaitUntilTasksComplete(const std::vector<FTask*>& tasks) {
    std::unordered_set<const void*> owners;
    for (FTask* task : tasks) if (task) owners.insert(task->FrameOwner);
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        bool done = true;
        for (FTask* task : tasks) if (task && !task->bDone) { done = false; break; }
        if (done) {
            for (FTask* task : tasks) if (task && task->Error) std::rethrow_exception(task->Error);
            return;
        }
        auto ready = std::find_if(gameQueue_.begin(), gameQueue_.end(),
            [&](FTask* task) { return owners.count(task->FrameOwner) != 0; });
        if (ready != gameQueue_.end()) {
            FTask* task = *ready; gameQueue_.erase(ready);
            lock.unlock(); Execute(task, false); lock.lock();
        } else {
            if (!workers_ && !shuttingDown_) {
                bool pendingWorker = false;
                for (const auto& item : tasks_) {
                    FTask* task = item.get();
                    if (task->Thread == ENamedThread::AnyThread && task->Dispatched && !task->Queued && !task->bDone && task->RemainingPrereqs == 0)
                        { pendingWorker = true; break; }
                }
                if (pendingWorker) { EnsureWorkersLocked(0); QueueReadyWorkersLocked(); continue; }
            }
            changed_.wait(lock);
        }
    }
}
void FTaskGraph::ReleaseFrameTasks(const std::vector<FTask*>& tasks) {
    if (tasks.empty()) return;
    const std::unordered_set<FTask*> ownedTasks(tasks.begin(), tasks.end());
    const auto owned = [&](FTask* task) { return ownedTasks.count(task) != 0; };
    std::lock_guard<std::mutex> lock(mutex_);
    for (FTask* task : tasks) assert(!task->Dispatched || task->bDone);
    gameQueue_.erase(std::remove_if(gameQueue_.begin(), gameQueue_.end(), owned), gameQueue_.end());
    tasks_.erase(std::remove_if(tasks_.begin(), tasks_.end(),
        [&](const std::unique_ptr<FTask>& task) { return owned(task.get()); }), tasks_.end());
}
void FTaskGraph::WaitForDispatchedTasks(const std::vector<FTask*>& tasks) noexcept {
    std::vector<FTask*> dispatched;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (FTask* task : tasks) if (task && task->Dispatched) dispatched.push_back(task);
    }
    try { WaitUntilTasksComplete(dispatched); } catch (...) {}
}
void FTaskGraph::ReleaseFrameTasks() {
    std::vector<FTask*> unowned;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& task : tasks_) if (!task->FrameOwner) unowned.push_back(task.get());
    }
    ReleaseFrameTasks(unowned);
}
