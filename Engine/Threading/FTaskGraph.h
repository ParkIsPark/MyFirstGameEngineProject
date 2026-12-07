#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <deque>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <vector>

enum class ENamedThread { GameThread, AnyThread };
class ThreadPool;
class FTask {
public:
    std::function<void()> Work;
    ENamedThread Thread = ENamedThread::GameThread;
    std::atomic<int> RemainingPrereqs{0};
    std::vector<FTask*> Subsequents;
    std::atomic<bool> bDone{false};
private:
    friend class FTaskGraph;
    bool Dispatched = false;
    bool Queued = false;
    const void* FrameOwner = nullptr;
    std::exception_ptr Error;
};
class FTaskGraph {
public:
    static FTaskGraph& Get();
    void Startup(int workers);
    void Shutdown();
    FTask* CreateTask(std::function<void()> work, ENamedThread thread, const void* frameOwner = nullptr);
    void AddPrerequisite(FTask* task, FTask* prereq);
    void Dispatch(FTask* task);
    void WaitUntilTasksComplete(const std::vector<FTask*>& tasks);
    void WaitForDispatchedTasks(const std::vector<FTask*>& tasks) noexcept;
    void ReleaseFrameTasks();
    void ReleaseFrameTasks(const std::vector<FTask*>& tasks);
    std::uint64_t WorkerTasksExecuted() const { return workerTasksExecuted_.load(); }
private:
    FTaskGraph() = default;
    ~FTaskGraph();
    void QueueReady(FTask* task);
    void Execute(FTask* task, bool worker);
    void EnsureWorkersLocked(int workers);
    void QueueReadyWorkersLocked();
    std::unique_ptr<ThreadPool> workers_;
    std::vector<std::unique_ptr<FTask>> tasks_;
    std::deque<FTask*> gameQueue_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    bool shuttingDown_ = false;
    std::size_t workersInFlight_ = 0;
    std::atomic<std::uint64_t> workerTasksExecuted_{0};
};
