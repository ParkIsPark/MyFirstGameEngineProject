#pragma once
#include <utility>
template<class F> void EnqueueRenderCommand(const char*, F&& command) { std::forward<F>(command)(); }
