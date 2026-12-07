#pragma once
#include <functional>
#include <future>

enum class ERenderThreadMode { Off, On };
void StartRenderingThread(ERenderThreadMode mode, std::function<void()> makeContextCurrentOnRenderThread);
void StopRenderingThread();
bool IsRenderingThreadRunning();
bool IsInGameThread();
bool IsInRenderingThread();
void FlushRenderingCommands();
void SubmitRenderingCommand(const char* name, std::function<void()> command);

class FFrameEndSync {
public:
    void Sync();
private:
    std::shared_future<void> previous_;
};
