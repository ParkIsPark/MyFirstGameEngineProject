#pragma once
#include "TickFunction.h"
#include <array>
#include <functional>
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
    struct FQueuedTick { FTickFunction* Function; float DeltaTime; };
    std::vector<FTickFunction*> Functions;
    std::array<std::vector<FQueuedTick>, TG_MAX> Groups;
    ELevelTick FrameTickType = LEVELTICK_All;
};
