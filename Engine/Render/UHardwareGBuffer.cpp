#include "RenderCommand.h"
#include "UHardwareGBuffer.h"
#include "RHIDeviceFactory.h"
#include <algorithm>
#include <string>

namespace {
constexpr ERHIPixelFormat ColorFormats[] = {
    ERHIPixelFormat::RGBA32F, ERHIPixelFormat::RGBA32F, ERHIPixelFormat::RGBA32F,
    ERHIPixelFormat::RGBA32F, ERHIPixelFormat::RGBA32F, ERHIPixelFormat::RG32UI,
    ERHIPixelFormat::RGBA16F, ERHIPixelFormat::RGBA16F
};
FRHIRenderPassDesc GeometryPass(const UHardwareGBuffer& buffer, bool clear) {
    FRHIRenderPassDesc pass; pass.width=buffer.Width(); pass.height=buffer.Height();
    const float values[8][4]={{0,0,0,0},{0,0,1,0},{0,0,1,2},{1,1,1,0},{0,0,0,0},{0,0,0,0},{0,0,0,0},{0,0,0,0}};
    for (unsigned i=0;i<8;++i) { FRHIColorAttachment color; color.texture=buffer.ColorTexture(i);
        color.load=clear ? ERHILoadOp::Clear : ERHILoadOp::Load;
        for (unsigned j=0;j<4;++j) color.clear[j]=values[i][j]; pass.colors.push_back(color); }
    pass.depth.texture=buffer.DepthTexture(); pass.depth.load=clear ? ERHILoadOp::Clear : ERHILoadOp::Load;
    return pass;
}
}
UHardwareGBuffer::~UHardwareGBuffer() noexcept { Release(); }
FRHITextureDesc UHardwareGBuffer::PooledColorDesc(unsigned index, int width, int height) {
    FRHITextureDesc desc; desc.width=width; desc.height=height; desc.format=ColorFormats[index]; desc.renderTarget=true; return desc;
}
FRHITextureDesc UHardwareGBuffer::PooledDepthDesc(int width, int height) {
    FRHITextureDesc desc; desc.width=width; desc.height=height; desc.format=ERHIPixelFormat::Depth24; desc.depthStencil=true; return desc;
}
bool UHardwareGBuffer::BindPooled(FRHITexture* const* colors, FRHITexture* depth, int width, int height, std::uint64_t generation, FRHIDevice& device) {
    if (boundForGeometry_ || !colors || !depth || width<=0 || height<=0 || !generation || device.ContextGeneration()!=generation) return false;
    for (unsigned i=0;i<ColorTextureCount;++i) if (!colors[i]) return false;
    if (complete_ && (!borrowed_ || contextGeneration_!=generation)) Release();
    bool changed=!complete_ || width_!=width || height_!=height;
    for (unsigned i=0;i<ColorTextureCount;++i) changed |= borrowedColorIds_[i]!=colors[i]->ResourceId();
    changed |= borrowedDepthId_!=depth->ResourceId();
    borrowed_=true; borrowedDepth_=depth; borrowedDepthId_=depth->ResourceId(); device_=&device;
    for (unsigned i=0;i<ColorTextureCount;++i) { borrowedColors_[i]=colors[i]; borrowedColorIds_[i]=colors[i]->ResourceId(); }
    width_=width; height_=height; contextGeneration_=generation; complete_=true;
    if (changed) ++resourceRevision_;
    return true;
}
bool UHardwareGBuffer::Resize(int width, int height, std::uint64_t generation) {
    if (boundForGeometry_ || width<=0 || height<=0 || !generation) return false;
    if (complete_ && width==width_ && height==height_ && contextGeneration_==generation) return true;
    std::unique_ptr<FRHIDevice> candidate;
    FRHIDevice* limitDevice=ownedDevice_.get();
    if (!limitDevice || limitDevice->ContextGeneration()!=generation) {
        std::string error; candidate=CreateRHIDevice(ERHIBackend::OpenGL,generation,error); if (!candidate) return false;
        limitDevice=candidate.get();
    }
    int attachments=0,drawBuffers=0,size=0; limitDevice->RenderTargetLimits(attachments,drawBuffers,size);
    if (attachments<int(ColorTextureCount) || drawBuffers<int(ColorTextureCount) || width>size || height>size) return false;
    if (candidate) { if (complete_) Release(); ownedDevice_=std::move(candidate); }
    if (complete_) { DeleteCurrentResources(); }
    device_=ownedDevice_.get();
    for (unsigned i=0;i<ColorTextureCount;++i) {
        colorResources_[i]=device_->CreateTexture(PooledColorDesc(i,width,height));
        if (!colorResources_[i]) { DeleteCurrentResources(); return false; }
        ++resourceAllocations_;
    }
    depthResource_=device_->CreateTexture(PooledDepthDesc(width,height));
    if (!depthResource_) { DeleteCurrentResources(); return false; }
    ++resourceAllocations_; borrowed_=false; width_=width; height_=height; contextGeneration_=generation;
    complete_=true; ++resourceRevision_; return true;
}
bool UHardwareGBuffer::BindForGeometry() {
    if (!complete_ || boundForGeometry_ || !device_) return false;
    boundCommands_=device_->CreateCommandList(); if (!boundCommands_) return false;
    boundCommands_->BeginRenderPass(GeometryPass(*this,false)); boundForGeometry_=true; return true;
}
void UHardwareGBuffer::EndGeometry() noexcept {
    if (!boundForGeometry_) return;
    boundCommands_->EndRenderPass(); boundCommands_.reset(); boundForGeometry_=false;
}
void UHardwareGBuffer::Clear() {
    if (!complete_ || !device_) return;
    if (boundCommands_) { boundCommands_->BeginRenderPass(GeometryPass(*this,true)); return; }
    auto commands=device_->CreateCommandList(); if (!commands) return;
    commands->BeginRenderPass(GeometryPass(*this,true)); commands->EndRenderPass();
}
void UHardwareGBuffer::Release() noexcept {
    if (IsRenderingThreadRunning() && !IsInRenderingThread()) { EnqueueRenderCommand("ReleaseGBuffer",[this] { Release(); }); FlushRenderingCommands(); return; }
    EndGeometry(); DeleteCurrentResources(); ownedDevice_.reset(); device_=nullptr;
}
std::size_t UHardwareGBuffer::OwnedTextureCount() const {
    std::size_t count=DepthTexture() ? 1u : 0u; for (unsigned i=0;i<ColorTextureCount;++i) if (ColorTexture(i)) ++count; return count;
}
std::uint64_t UHardwareGBuffer::ResourceIdentity() const {
    std::uint64_t hash=1469598103934665603ull;
    for (unsigned i=0;i<ColorTextureCount;++i) {
        const auto id=borrowed_ ? borrowedColorIds_[i] : (colorResources_[i] ? colorResources_[i]->ResourceId() : 0);
        hash=(hash^id)*1099511628211ull;
    }
    const auto depthId=borrowed_ ? borrowedDepthId_ : (depthResource_ ? depthResource_->ResourceId() : 0);
    return (hash^depthId)*1099511628211ull;
}
void UHardwareGBuffer::DeleteCurrentResources() noexcept {
    if (!borrowed_ && device_ && device_->IsContextActive()) { if (depthResource_) ++releasedResources_; for (const auto& tex:colorResources_) if (tex) ++releasedResources_; }
    ForgetCurrentResources();
}
void UHardwareGBuffer::ForgetCurrentResources() noexcept {
    depthResource_.reset(); for (auto& tex:colorResources_) tex.reset();
    std::fill(std::begin(borrowedColors_),std::end(borrowedColors_),nullptr); borrowedDepth_=nullptr; borrowed_=false;
    std::fill(std::begin(borrowedColorIds_),std::end(borrowedColorIds_),0); borrowedDepthId_=0;
    width_=height_=0; contextGeneration_=0; complete_=false; boundForGeometry_=false;
}
