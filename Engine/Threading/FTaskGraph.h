#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <deque>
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
    void ReleaseFrameTasks();
    void ReleaseFrameTasks(const std::vector<FTask*>& tasks);
private:
    FTaskGraph() = default;
    ~FTaskGraph();
    void QueueReady(FTask* task);
    std::unique_ptr<ThreadPool> workers_;
    std::vector<std::unique_ptr<FTask>> tasks_;
    std::deque<FTask*> gameQueue_;
};
