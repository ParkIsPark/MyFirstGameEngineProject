#pragma once
#include "../Input/FInputState.h"
#include "../Render/RenderingThread.h"
#include <string>

class Engine;
bool ShouldQuitGame(const FInputState& input);

class IUIFrame
{
public:
    virtual ~IUIFrame() = default;
    virtual void BeginFrame() = 0;
    virtual void EndFrame() = 0;
};

class FEngineLoop
{
public:
    static constexpr float kMaxDeltaSeconds = 0.1f;

    int Init(Engine& engine);
    void Tick();
    bool ShouldExit() const;
    void Exit();
    bool CaptureFinalFrame(const std::string& path);

private:
    friend int GuardedMain(Engine&, int, char**, const char*);
    const char* projectPath_ = nullptr;
    Engine* engine_ = nullptr;
    double lastTime_ = 0.0;
    FInputState input_;
    FFrameEndSync frameSync_;
    bool finalCapture_ = false;
    bool SubmitGameWidgets(bool clearBackground);
};

int GuardedMain(Engine& engine, int argc, char** argv);
int GuardedMain(Engine& engine, int argc, char** argv, const char* projectPath);
