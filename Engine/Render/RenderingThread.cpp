#include "RenderingThread.h"
#include <cassert>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <algorithm>
#include <chrono>
#include <atomic>
#include <vector>
#define GLFW_INCLUDE_NONE
#define GLFW_DLL
#include <GLFW/glfw3.h>

using FTimingClock = std::chrono::steady_clock;
struct FRenderFrameTiming {
    std::mutex mutex;
    FTimingClock::time_point gameStart = FTimingClock::now(), gameEnd;
    bool gameFinished = false, renderFinished = false;
    std::shared_ptr<FRenderFrameTiming> previous;
    std::shared_ptr<FRenderFrameTiming> previousPrevious;
    std::vector<std::pair<FTimingClock::time_point, FTimingClock::time_point>> renderIntervals;
};

namespace {
struct FCommand { std::string name; std::function<void()> execute; };
struct FQueue {
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<FCommand> commands;
    std::thread worker;
    std::thread::id game = std::this_thread::get_id(), render;
    bool running = false, stopping = false;
    GLFWwindow* context = nullptr;
};
FQueue& Queue() { static FQueue queue; return queue; }
std::mutex timingMutex;
FRenderThreadTiming timingSnapshot;
std::atomic<bool> checkPresentErrors{false};
std::atomic<std::uint64_t> presentErrors{0};
std::weak_ptr<FRenderFrameTiming> lastFrame;
thread_local std::shared_ptr<FRenderFrameTiming> activeRenderFrame;
void PublishTiming(FRenderFrameTiming& frame) {
    if (!frame.gameFinished || !frame.renderFinished) return;
    const auto ms = [](auto duration) { return std::chrono::duration<double, std::milli>(duration).count(); };
    const auto intersection = [&](const FRenderFrameTiming& renderFrame) {
        double total = 0;
        for (const auto& interval : renderFrame.renderIntervals) {
            const auto start = (std::max)(frame.gameStart, interval.first);
            const auto end = (std::min)(frame.gameEnd, interval.second);
            if (end > start) total += ms(end - start);
        }
        return total;
    };
    double overlap = intersection(frame);
    if (frame.previous) {
        std::lock_guard<std::mutex> previousLock(frame.previous->mutex);
        if (frame.previous->renderFinished) overlap += intersection(*frame.previous);
    }
    if (frame.previousPrevious) {
        std::lock_guard<std::mutex> previousLock(frame.previousPrevious->mutex);
        if (frame.previousPrevious->renderFinished) overlap += intersection(*frame.previousPrevious);
    }
    std::lock_guard<std::mutex> lock(timingMutex);
    timingSnapshot.gameThreadMs = ms(frame.gameEnd - frame.gameStart);
    timingSnapshot.renderThreadMs = 0;
    for (const auto& interval : frame.renderIntervals)
        timingSnapshot.renderThreadMs += ms(interval.second - interval.first);
    timingSnapshot.overlapMs = overlap;
    ++timingSnapshot.renderThreadFrames;
    if (overlap > 0) ++timingSnapshot.overlappingFrames;
    frame.previous.reset();
    frame.previousPrevious.reset();
}
}
std::shared_ptr<FRenderFrameTiming> BeginRenderFrameTiming() {
    if (!IsRenderingThreadRunning()) return nullptr;
    auto frame = std::make_shared<FRenderFrameTiming>();
    frame->previous = lastFrame.lock();
    if (frame->previous) {
        std::lock_guard<std::mutex> lock(frame->previous->mutex);
        frame->previousPrevious = frame->previous->previous;
    }
    lastFrame = frame;
    return frame;
}
void BeginRenderWork(const std::shared_ptr<FRenderFrameTiming>& frame) {
    if (frame) activeRenderFrame = frame;
}
void EndGameWork(const std::shared_ptr<FRenderFrameTiming>& frame) {
    if (!frame) return;
    std::lock_guard<std::mutex> lock(frame->mutex);
    frame->gameEnd = FTimingClock::now(); frame->gameFinished = true; PublishTiming(*frame);
}
void EndRenderWork(const std::shared_ptr<FRenderFrameTiming>& frame) {
    if (!frame) return;
    std::lock_guard<std::mutex> lock(frame->mutex);
    frame->renderFinished = true; PublishTiming(*frame);
    activeRenderFrame.reset();
}
FRenderThreadTiming GetRenderThreadTiming() {
    std::lock_guard<std::mutex> lock(timingMutex); return timingSnapshot;
}
void SetRenderPresentErrorChecking(bool enabled) { checkPresentErrors = enabled; }
bool RenderPresentErrorChecking() { return checkPresentErrors.load(); }
void RecordRenderPresentError() { ++presentErrors; }
std::uint64_t RenderPresentErrorCount() { return presentErrors.load(); }
void StartRenderingThread(ERenderThreadMode mode, std::function<void()> makeCurrent) {
    auto& q = Queue();
    assert(!q.running);
    { std::lock_guard<std::mutex> lock(timingMutex); timingSnapshot = {}; }
    lastFrame.reset();
    q.game = std::this_thread::get_id();
    if (mode == ERenderThreadMode::Off) return;
    q.context = makeCurrent ? glfwGetCurrentContext() : nullptr;
    if (q.context) glfwMakeContextCurrent(nullptr);
    q.stopping = false; q.running = true;
    q.worker = std::thread([&q, makeCurrent = std::move(makeCurrent)] {
        { std::lock_guard<std::mutex> lock(q.mutex); q.render = std::this_thread::get_id(); }
        if (makeCurrent) {
            makeCurrent();
            GLFWwindow* current = glfwGetCurrentContext();
            if (current) { std::lock_guard<std::mutex> lock(q.mutex); q.context = current; }
        }
        for (;;) {
            FCommand command;
            { std::unique_lock<std::mutex> lock(q.mutex);
              q.wake.wait(lock, [&] { return q.stopping || !q.commands.empty(); });
              if (q.commands.empty() && q.stopping) break;
              command = std::move(q.commands.front()); q.commands.pop_front(); }
            const auto workStart = FTimingClock::now();
            command.execute();
            const auto workEnd = FTimingClock::now();
            if (activeRenderFrame) {
                std::lock_guard<std::mutex> lock(activeRenderFrame->mutex);
                activeRenderFrame->renderIntervals.emplace_back(workStart, workEnd);
            }
        }
        if (makeCurrent && glfwGetCurrentContext()) glfwMakeContextCurrent(nullptr);
    });
}
void SubmitRenderingCommand(const char* name, std::function<void()> command) {
    auto& q = Queue();
    { std::lock_guard<std::mutex> lock(q.mutex);
      if (q.running) {
          q.commands.push_back({name ? name : "", std::move(command)}); q.wake.notify_one(); return;
      } }
    command();
}
void FlushRenderingCommands() {
    if (!IsRenderingThreadRunning() || IsInRenderingThread()) return;
    auto done = std::make_shared<std::promise<void>>(); auto future = done->get_future();
    SubmitRenderingCommand("FlushRenderingCommands", [done] { done->set_value(); }); future.wait();
}
void StopRenderingThread() {
    auto& q = Queue();
    if (!IsRenderingThreadRunning()) return;
    FlushRenderingCommands();
    { std::lock_guard<std::mutex> lock(q.mutex); q.stopping = true; }
    q.wake.notify_one(); q.worker.join();
    if (q.context) glfwMakeContextCurrent(q.context);
    { std::lock_guard<std::mutex> lock(q.mutex); q.running = false; q.render = {}; q.context = nullptr; }
}
bool IsRenderingThreadRunning() { auto& q = Queue(); std::lock_guard<std::mutex> lock(q.mutex); return q.running; }
bool IsInGameThread() { auto& q = Queue(); std::lock_guard<std::mutex> lock(q.mutex); return std::this_thread::get_id() == q.game; }
bool IsInRenderingThread() { auto& q = Queue(); std::lock_guard<std::mutex> lock(q.mutex); return q.running ? std::this_thread::get_id() == q.render : std::this_thread::get_id() == q.game; }
void FFrameEndSync::Sync() {
    if (!IsRenderingThreadRunning()) { previous_ = {}; return; }
    auto done = std::make_shared<std::promise<void>>(); auto current = done->get_future().share();
    SubmitRenderingCommand("FrameEndFence", [done] { done->set_value(); });
    if (previous_.valid()) previous_.wait();
    previous_ = std::move(current);
}
