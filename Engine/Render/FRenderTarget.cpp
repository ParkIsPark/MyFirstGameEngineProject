#include "FRenderTarget.h"
#include "FOpenGLDevice.h"
#include "RenderCommand.h"

#include <GL/glew.h>

#include <utility>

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
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &state.framebuffer);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &state.readFramebuffer);
        glGetIntegerv(GL_VIEWPORT, state.viewport);
        return state;
    }

    void BindTarget(unsigned framebuffer, int width, int height) override
    {
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        glViewport(0, 0, width, height);
    }

    void RestoreBindingState(const FRenderTargetBindingState& state) noexcept override
    {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<unsigned>(state.framebuffer));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<unsigned>(state.readFramebuffer));
        glViewport(state.viewport[0], state.viewport[1],
                   state.viewport[2], state.viewport[3]);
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

void SetActiveRenderTargetContextGeneration(std::uint64_t generation) noexcept
{
    DefaultAdapter().SetActiveContextGeneration(generation);
}

std::uint64_t ActiveRenderTargetContextGeneration() noexcept
{
    return DefaultAdapter().ActiveContextGeneration();
}

FRenderTarget::FRenderTarget(ERenderTargetKind kind,
                             int width,
                             int height,
                             std::uint64_t contextGeneration,
                             IRenderTargetGLAdapter& adapter)
    : kind_(kind), width_(width), height_(height),
      contextGeneration_(contextGeneration), adapter_(&adapter)
{
}

FRenderTarget::~FRenderTarget()
{
    Release();
}

FRenderTarget::FRenderTarget(FRenderTarget&& other) noexcept
{
    MoveFrom(std::move(other));
}

FRenderTarget& FRenderTarget::operator=(FRenderTarget&& other) noexcept
{
    if (this != &other)
    {
        Release();
        MoveFrom(std::move(other));
    }
    return *this;
}

FRenderTarget FRenderTarget::DefaultFramebuffer(int width,
                                                int height,
                                                std::uint64_t contextGeneration)
{
    return FRenderTarget(ERenderTargetKind::DefaultFramebuffer,
                         width, height, contextGeneration, DefaultAdapter());
}

FRenderTarget FRenderTarget::ExternalTexture(FRHITexture& texture, std::uint64_t contextGeneration)
{
    FRenderTarget result(ERenderTargetKind::RHITexture, texture.Desc().width, texture.Desc().height, contextGeneration, DefaultAdapter());
    result.attachments_.colorResource=std::shared_ptr<FRHITexture>(&texture, [](FRHITexture*) {});
    return result;
}

FRenderTarget FRenderTarget::TextureViewport(FRHIDevice& device, int width,
                                             int height,
                                             std::uint64_t contextGeneration)
{
    FRenderTarget result(ERenderTargetKind::TextureViewport, width, height, contextGeneration, DefaultAdapter());
    result.device_ = &device;
    result.deviceUsesGL_ = dynamic_cast<FOpenGLDevice*>(&device) != nullptr;
    if (!result.AllocateTextureAttachments()) { result.width_ = 0; result.height_ = 0; }
    return result;
}

FRenderTarget FRenderTarget::TextureViewport(int width,
                                             int height,
                                             std::uint64_t contextGeneration,
                                             IRenderTargetGLAdapter& adapter)
{
    FRenderTarget result(ERenderTargetKind::TextureViewport,
                         width, height, contextGeneration, adapter);
    if (!result.AllocateTextureAttachments())
    {
        result.width_ = 0;
        result.height_ = 0;
    }
    return result;
}

bool FRenderTarget::Resize(int width, int height, std::uint64_t contextGeneration)
{
    if (width == width_ && height == height_ && contextGeneration == contextGeneration_ && IsValid()) return true;
    if (IsRenderingThreadRunning() && !IsInRenderingThread()) {
        auto result = std::make_shared<bool>(false);
        EnqueueRenderCommand("ResizeRenderTarget", [this, width, height, contextGeneration, result] {
            *result = Resize(width, height, contextGeneration);
        });
        FlushRenderingCommands();
        return *result;
    }
    if (width <= 0 || height <= 0 || contextGeneration == 0) return false;
    if (width == width_ && height == height_ && contextGeneration == contextGeneration_)
        return IsValid();

    if (kind_ == ERenderTargetKind::RHITexture) return false;
    if (kind_ == ERenderTargetKind::DefaultFramebuffer)
    {
        width_ = width;
        height_ = height;
        contextGeneration_ = contextGeneration;
        return true;
    }

    Release();
    width_ = width;
    height_ = height;
    contextGeneration_ = contextGeneration;
    if (!AllocateTextureAttachments())
    {
        width_ = 0;
        height_ = 0;
        return false;
    }
    return true;
}

bool FRenderTarget::IsValid() const
{
    if (width_ <= 0 || height_ <= 0 || contextGeneration_ == 0) return false;
    if (kind_ == ERenderTargetKind::DefaultFramebuffer) return true;
    if (kind_ == ERenderTargetKind::RHITexture) return attachments_.colorResource != nullptr;
    if (device_ && !deviceUsesGL_)
        return attachments_.colorResource && attachments_.depthResource;
    return attachments_.framebuffer != 0 && attachments_.colorTexture != 0
        && attachments_.depthAttachment != 0;
}

bool FRenderTarget::IsValidForContext(std::uint64_t contextGeneration) const
{
    return IsValid() && contextGeneration != 0 && contextGeneration_ == contextGeneration;
}

bool FRenderTarget::Begin()
{
    if (!adapter_ || !IsValid() || bound_
        || adapter_->ActiveContextGeneration() != contextGeneration_)
        return false;
    priorBinding_ = adapter_->CaptureBindingState();
    adapter_->BindTarget(kind_ == ERenderTargetKind::TextureViewport
        ? attachments_.framebuffer : 0, width_, height_);
    bound_ = true;
    return true;
}

void FRenderTarget::End() noexcept
{
    if (!bound_) return;
    if (adapter_ && adapter_->ActiveContextGeneration() == contextGeneration_)
        adapter_->RestoreBindingState(priorBinding_);
    bound_ = false;
}

void FRenderTarget::Release() noexcept
{
    if (IsRenderingThreadRunning() && !IsInRenderingThread()) {
        EnqueueRenderCommand("ReleaseRenderTarget", [this] { Release(); });
        FlushRenderingCommands();
        return;
    }
    End();
    if (adapter_ && (device_ && !deviceUsesGL_ ? true : adapter_->ActiveContextGeneration() == contextGeneration_)
        && (attachments_.framebuffer || attachments_.colorTexture
            || attachments_.depthAttachment || (device_ && attachments_.colorResource)))
    {
        adapter_->DeleteTextureViewport(attachments_);
        releasedResources_ += OwnedAttachmentCount();
        ++resourceRevision_;
    }
    attachments_ = {};
    uiTextureHandle_ = 0;
    width_ = 0;
    height_ = 0;
    contextGeneration_ = 0;
}

bool FRenderTarget::AllocateTextureAttachments()
{
    if (IsRenderingThreadRunning() && !IsInRenderingThread()) {
        auto result = std::make_shared<bool>(false);
        EnqueueRenderCommand("AllocateRenderTarget", [this, result] { *result = AllocateTextureAttachments(); });
        FlushRenderingCommands();
        return *result;
    }
    if (kind_ != ERenderTargetKind::TextureViewport || !adapter_
        || width_ <= 0 || height_ <= 0 || contextGeneration_ == 0
        || (!device_ && adapter_->ActiveContextGeneration() != contextGeneration_))
        return false;
    bool allocated = false;
    if (device_) {
        if (!device_->IsContextActive() || device_->ContextGeneration() != contextGeneration_) return false;
        FRHITextureDesc color; color.width=width_; color.height=height_; color.format=ERHIPixelFormat::RGB8; color.renderTarget=true;
        color.minFilter=ERHITextureFilter::Linear; color.magFilter=ERHITextureFilter::Linear;
        FRHITextureDesc depth; depth.width=width_; depth.height=height_; depth.format=ERHIPixelFormat::Depth24; depth.depthStencil=true;
        FRenderTargetAttachments created;
        created.colorResource=device_->CreateTexture(color); created.depthResource=device_->CreateTexture(depth);
        if (!created.colorResource || !created.depthResource) return false;
        created.colorTexture=created.colorResource->NativeHandle(); created.depthAttachment=created.depthResource->NativeHandle();
        if (auto* gl=dynamic_cast<FOpenGLDevice*>(device_)) {
            FRHIRenderPassDesc pass; pass.width=width_; pass.height=height_;
            pass.colors={{created.colorResource.get(),ERHILoadOp::Load}}; pass.depth.texture=created.depthResource.get();
            created.framebuffer=gl->AcquireFramebuffer(pass); if (!created.framebuffer) return false;
            created.framebufferOwner=gl->FramebufferCache();
        }
        uiTextureHandle_=device_->GetUITextureHandle(*created.colorResource);
        attachments_=std::move(created); allocated=true;
    } else allocated = adapter_->AllocateTextureViewport(width_, height_, attachments_);
    if (allocated)
    {
        resourceAllocations_ += OwnedAttachmentCount();
        ++resourceRevision_;
    }
    return allocated;
}

std::uint64_t FRenderTarget::ResourceIdentity() const
{
    std::uint64_t value = 1469598103934665603ull;
    if (device_ && attachments_.colorResource && !attachments_.colorTexture) {
        value = (value ^ attachments_.colorResource->ResourceId()) * 1099511628211ull;
        if (attachments_.depthResource) value = (value ^ attachments_.depthResource->ResourceId()) * 1099511628211ull;
        return value;
    }
    for (unsigned name : {attachments_.framebuffer, attachments_.colorTexture,
                          attachments_.depthAttachment})
        value = (value ^ name) * 1099511628211ull;
    return value;
}

void FRenderTarget::MoveFrom(FRenderTarget&& other) noexcept
{
    kind_ = other.kind_;
    width_ = other.width_;
    height_ = other.height_;
    contextGeneration_ = other.contextGeneration_;
    attachments_ = other.attachments_;
    priorBinding_ = other.priorBinding_;
    adapter_ = other.adapter_;
    device_ = other.device_;
    deviceUsesGL_ = other.deviceUsesGL_;
    uiTextureHandle_ = other.uiTextureHandle_;
    bound_ = other.bound_;
    resourceRevision_ = other.resourceRevision_;
    resourceAllocations_ = other.resourceAllocations_;
    releasedResources_ = other.releasedResources_;
    other.width_ = 0;
    other.height_ = 0;
    other.contextGeneration_ = 0;
    other.attachments_ = {};
    other.adapter_ = nullptr;
    other.device_ = nullptr;
    other.deviceUsesGL_ = false;
    other.uiTextureHandle_ = 0;
    other.bound_ = false;
    other.resourceRevision_ = 0;
    other.resourceAllocations_ = 0;
    other.releasedResources_ = 0;
}
