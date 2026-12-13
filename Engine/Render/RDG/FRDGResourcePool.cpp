#include "FRDGResourcePool.h"
#include <algorithm>
#include <stdexcept>

namespace {
bool SameDesc(const FRHITextureDesc& a, const FRHITextureDesc& b)
{
    return a.width==b.width && a.height==b.height && a.format==b.format &&
        a.renderTarget==b.renderTarget && a.depthStencil==b.depthStencil && a.shaderResource==b.shaderResource && a.cube==b.cube &&
        a.storage==b.storage && a.arrayLayers==b.arrayLayers &&
        a.minFilter==b.minFilter && a.magFilter==b.magFilter && a.addressU==b.addressU && a.addressV==b.addressV &&
        a.generateMipmaps==b.generateMipmaps && a.anisotropy==b.anisotropy;
}
}
void FRDGResourcePool::BeginFrame(std::uint64_t generation)
{
    if (!generation) throw std::invalid_argument("RDG requires a context generation");
    if (generation_ != generation) { entries_.clear(); generation_=generation; frame_=0; }
    ++frame_; Trim();
}
FRHITexture* FRDGResourcePool::Acquire(FRHIDevice& device, const FRHITextureDesc& desc)
{
    if (!generation_ || device.ContextGeneration()!=generation_) throw std::invalid_argument("RDG pool context mismatch");
    if (desc.initialData) throw std::invalid_argument("RDG pooled textures cannot have initial data");
    for (auto& entry:entries_) if (!entry.used && !entry.extracted && SameDesc(entry.texture->Desc(),desc)) {
        entry.used=true; entry.lastFrame=frame_; return entry.texture.get();
    }
    auto texture=device.CreateTexture(desc); if (!texture) throw std::runtime_error("RDG texture allocation failed");
    FRHITexture* result=texture.get(); entries_.push_back({std::move(texture),true,false,frame_}); ++allocationCount_; return result;
}
void FRDGResourcePool::Release(FRHITexture* texture)
{
    for (auto& entry:entries_) if (entry.texture.get()==texture) { entry.used=false; entry.lastFrame=frame_; return; }
    throw std::invalid_argument("RDG texture not owned by pool");
}
void FRDGResourcePool::PinExtraction(FRHITexture* texture)
{
    for (auto& entry:entries_) if (entry.texture.get()==texture) { entry.extracted=true; return; }
    throw std::invalid_argument("RDG extraction texture not owned by pool");
}
void FRDGResourcePool::ReleaseExtraction(FRHITexture* texture)
{
    for (auto& entry:entries_) if (entry.texture.get()==texture && entry.extracted) { entry.extracted=false; entry.lastFrame=frame_; return; }
    throw std::invalid_argument("RDG texture is not extracted");
}
void FRDGResourcePool::Trim()
{
    const auto before=entries_.size();
    entries_.erase(std::remove_if(entries_.begin(),entries_.end(),[this](const FEntry& e) {
        return !e.used && !e.extracted && frame_ - e.lastFrame >= TrimAfterFrames;
    }),entries_.end());
    releaseCount_+=before-entries_.size();
}
void FRDGResourcePool::Reset(std::uint64_t activeGeneration)
{
    if (generation_ && generation_==activeGeneration) releaseCount_+=entries_.size();
    entries_.clear(); generation_=0; frame_=0;
}
