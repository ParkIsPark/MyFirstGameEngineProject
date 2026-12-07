#pragma once
#include "RenderingThread.h"
#include <utility>
template<class F> void EnqueueRenderCommand(const char* name, F&& command) {
    SubmitRenderingCommand(name, std::forward<F>(command));
}
