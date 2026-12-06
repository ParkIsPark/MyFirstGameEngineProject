#pragma once

#include <memory>

// Captures the external state used by geometry and fullscreen passes.
class FOpenGLStateScope
{
public:
    FOpenGLStateScope();
    ~FOpenGLStateScope();
    FOpenGLStateScope(const FOpenGLStateScope&) = delete;
    FOpenGLStateScope& operator=(const FOpenGLStateScope&) = delete;
private:
    struct FImpl;
    std::unique_ptr<FImpl> impl_;
};
