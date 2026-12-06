#pragma once
#include <cstdint>
#include <functional>
#include <unordered_map>
struct FTimerHandle {
    uint64_t Handle = 0;
    bool IsValid() const { return Handle != 0; }
    void Invalidate() { Handle = 0; }
};
class FTimerManager {
public:
    FTimerHandle SetTimer(std::function<void()> Callback, float Rate, bool bLoop, float FirstDelay = -1.f);
    void ClearTimer(FTimerHandle& Handle);
    void ClearAllTimers();
    bool IsTimerActive(FTimerHandle Handle) const;
    float GetTimerRemaining(FTimerHandle Handle) const;
    void Tick(float DeltaSeconds, const std::function<bool()>& AfterCallback = {});
private:
    struct FTimer { std::function<void()> Callback; float Rate; float Remaining; bool bLoop; };
    std::unordered_map<uint64_t, FTimer> Timers;
    uint64_t NextHandle = 1;
};
