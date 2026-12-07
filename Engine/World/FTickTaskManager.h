#pragma once
#include "TickFunction.h"
#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

class FTickTaskManager {
public:
    ~FTickTaskManager();
    void AddTickFunction(FTickFunction* Function);
    void RemoveTickFunction(FTickFunction* Function);
    void StartFrame(float WorldDeltaSeconds, ELevelTick TickType, bool bPaused);
    void RunTickGroup(ETickingGroup Group, const std::function<bool()>& AfterTick = {});
    void EndFrame();
    FTask* CreateFrameTask(std::function<void()> Work, FTickFunction* Dependent);
    unsigned AnyThreadTicks() const { return AnyTicks.load(); }
    unsigned WorkerTasks() const { return WorkerJobs.load(); }
    using FClock = std::chrono::steady_clock;
    const std::vector<std::pair<FClock::time_point, FClock::time_point>>& DuringIntervals() const { return DuringWork; }
private:
    struct FQueuedTick {
        FQueuedTick(FTickFunction* function, float delta) : Function(function), DeltaTime(delta) {}
        FTickFunction* Function;
        float DeltaTime;
        FTask* Task = nullptr;
        std::mutex WorkerMutex;
    };
    std::vector<FTickFunction*> Functions;
    std::array<std::vector<std::shared_ptr<FQueuedTick>>, TG_MAX> Groups;
    std::unordered_map<FTickFunction*, std::shared_ptr<FQueuedTick>> FrameTicks;
    std::vector<FTask*> FrameTasks;
    uint64_t FrameNumber = 0;
    std::atomic<bool> ContinueGroup{true};
    std::atomic<unsigned> AnyTicks{0};
    std::atomic<unsigned> WorkerJobs{0};
    ETickingGroup CurrentGroup = TG_PrePhysics;
    std::vector<std::pair<FClock::time_point, FClock::time_point>> DuringWork;
    const std::function<bool()>* AfterTick = nullptr;
    ELevelTick FrameTickType = LEVELTICK_All;
};
