#include "FTimerManager.h"
#include <utility>
#include <vector>
#include <cmath>
FTimerHandle FTimerManager::SetTimer(std::function<void()> Callback, float Rate, bool bLoop, float FirstDelay) {
    if (Rate <= 0.f || !Callback) return {};
    FTimerHandle Handle{NextHandle++};
    Timers.emplace(Handle.Handle, FTimer{std::move(Callback), Rate, FirstDelay < 0.f ? Rate : FirstDelay, bLoop});
    return Handle;
}
void FTimerManager::ClearTimer(FTimerHandle& Handle) { Timers.erase(Handle.Handle); Handle.Invalidate(); }
void FTimerManager::ClearAllTimers() { Timers.clear(); }
bool FTimerManager::IsTimerActive(FTimerHandle Handle) const { return Timers.find(Handle.Handle) != Timers.end(); }
float FTimerManager::GetTimerRemaining(FTimerHandle Handle) const {
    const auto It = Timers.find(Handle.Handle);
    return It == Timers.end() ? -1.f : It->second.Remaining;
}
void FTimerManager::Tick(float DeltaSeconds, const std::function<bool()>& AfterCallback) {
    std::vector<uint64_t> Handles;
    Handles.reserve(Timers.size());
    for (const auto& Pair : Timers) Handles.push_back(Pair.first);
    for (const auto Id : Handles) {
        auto It = Timers.find(Id);
        if (It == Timers.end()) continue;
        It->second.Remaining -= DeltaSeconds;
        if (It->second.Remaining > 0.f) continue;
        auto Callback = It->second.Callback;
        if (It->second.bLoop) It->second.Remaining = It->second.Rate - std::fmod(-It->second.Remaining, It->second.Rate);
        else Timers.erase(It);
        Callback();
        if (AfterCallback && !AfterCallback()) break;
    }
}
