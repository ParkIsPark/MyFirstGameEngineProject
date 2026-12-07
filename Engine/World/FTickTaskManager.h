#pragma once
#include "TickFunction.h"
#include <array>
#include <functional>
#include <memory>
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
private:
    struct FQueuedTick { FTickFunction* Function; float DeltaTime; FTask* Task = nullptr; };
    std::vector<FTickFunction*> Functions;
    std::array<std::vector<std::shared_ptr<FQueuedTick>>, TG_MAX> Groups;
    std::unordered_map<FTickFunction*, std::shared_ptr<FQueuedTick>> FrameTicks;
    std::vector<FTask*> FrameTasks;
    uint64_t FrameNumber = 0;
    bool ContinueGroup = true;
    const std::function<bool()>* AfterTick = nullptr;
    ELevelTick FrameTickType = LEVELTICK_All;
};
