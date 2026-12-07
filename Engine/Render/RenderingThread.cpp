#include "RenderingThread.h"
#include <cassert>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#define GLFW_INCLUDE_NONE
#define GLFW_DLL
#include <GLFW/glfw3.h>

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
}
void StartRenderingThread(ERenderThreadMode mode, std::function<void()> makeCurrent) {
    auto& q = Queue();
    assert(!q.running);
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
            command.execute();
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
