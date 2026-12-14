#pragma once
#include "../Core/EngineAPI.h"
#include <functional>
#include <future>
#include <cstdint>
#include <memory>

enum class ERenderThreadMode { Off, On };
void StartRenderingThread(ERenderThreadMode mode, std::function<void()> makeContextCurrentOnRenderThread);
void StopRenderingThread();
ENGINE_API bool IsRenderingThreadRunning();
ENGINE_API bool IsInGameThread();
ENGINE_API bool IsInRenderingThread();
void FlushRenderingCommands();
void SubmitRenderingCommand(const char* name, std::function<void()> command);

struct FRenderThreadTiming {
    double gameThreadMs = 0, renderThreadMs = 0, overlapMs = 0;
    std::uint64_t renderThreadFrames = 0;
    std::uint64_t overlappingFrames = 0;
};
struct FRenderFrameTiming;
std::shared_ptr<FRenderFrameTiming> BeginRenderFrameTiming();
void BeginRenderWork(const std::shared_ptr<FRenderFrameTiming>& frame);
void EndGameWork(const std::shared_ptr<FRenderFrameTiming>& frame);
void EndRenderWork(const std::shared_ptr<FRenderFrameTiming>& frame);
FRenderThreadTiming GetRenderThreadTiming();
void SetRenderPresentErrorChecking(bool enabled);
bool RenderPresentErrorChecking();
void RecordRenderPresentError();
std::uint64_t RenderPresentErrorCount();

class FFrameEndSync {
public:
    void Sync();
private:
    std::shared_future<void> previous_;
};
