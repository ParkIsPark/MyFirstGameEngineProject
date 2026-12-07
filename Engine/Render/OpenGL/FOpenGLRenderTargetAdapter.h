#pragma once
#include "FRenderTarget.h"
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include <GL/glew.h>
#endif

namespace
{
class FOpenGLRenderTargetAdapter final : public IRenderTargetGLAdapter
{
public:
    std::uint64_t ActiveContextGeneration() const noexcept override
    {
        return activeGeneration_;
    }

    void SetActiveContextGeneration(std::uint64_t generation) noexcept
    {
        activeGeneration_ = generation;
    }

    bool AllocateTextureViewport(int width, int height,
                                 FRenderTargetAttachments& out) override
    {
        (void)width; (void)height; (void)out;
        return false;
    }

    void DeleteTextureViewport(const FRenderTargetAttachments& attachments) noexcept override
    {
        (void)attachments; // RHI texture destruction invalidates the cached framebuffer.
    }

    FRenderTargetBindingState CaptureBindingState() override
    {
        FRenderTargetBindingState state;
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &state.framebuffer);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &state.readFramebuffer);
        glGetIntegerv(GL_VIEWPORT, state.viewport);
#endif
        return state;
    }

    void BindTarget(unsigned framebuffer, int width, int height) override
    {
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glViewport(0, 0, width, height);
#else
        (void)framebuffer; (void)width; (void)height;
#endif
    }

    void RestoreBindingState(const FRenderTargetBindingState& state) noexcept override
    {
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<unsigned>(state.framebuffer));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<unsigned>(state.readFramebuffer));
        glViewport(state.viewport[0], state.viewport[1],
                   state.viewport[2], state.viewport[3]);
#else
        (void)state;
#endif
    }

private:
    std::uint64_t activeGeneration_ = 0;
};

FOpenGLRenderTargetAdapter& DefaultAdapter()
{
    static FOpenGLRenderTargetAdapter adapter;
    return adapter;
}
} // namespace

