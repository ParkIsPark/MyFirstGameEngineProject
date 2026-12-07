#include "FRDGBuilder.h"
#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {
bool IsWrite(ERDGAccess a) { return a==ERDGAccess::Write || a==ERDGAccess::DepthWrite; }
bool IsRead(ERDGAccess a) { return a==ERDGAccess::Read || a==ERDGAccess::DepthRead; }
const char* AccessName(ERDGAccess a) {
    switch(a) { case ERDGAccess::Read:return "Read"; case ERDGAccess::Write:return "Write";
    case ERDGAccess::DepthRead:return "DepthRead"; case ERDGAccess::DepthWrite:return "DepthWrite"; }
    return "Unknown";
}
}
FRDGBuilder::FRDGBuilder(FRHIDevice& device, FRDGResourcePool& pool, std::uint64_t generation)
    : device_(device), pool_(pool), generation_(generation)
{
    if (!generation || device.ContextGeneration()!=generation) throw std::invalid_argument("RDG context mismatch");
    pool_.BeginFrame(generation);
}
void FRDGBuilder::Validate(FRDGTextureHandle handle) const
{
    if (!handle.IsValid() || handle.index>=textures_.size()) throw std::out_of_range("invalid RDG texture handle");
}
FRDGTextureHandle FRDGBuilder::CreateTexture(const FRHITextureDesc& desc, const char* name)
{
    if (executed_) throw std::logic_error("RDG graph already executed");
    if (desc.initialData) throw std::invalid_argument("RDG transient texture cannot have initial data");
    FRDGTextureHandle h{static_cast<std::uint32_t>(textures_.size())};
    FTexture texture; texture.desc=desc; texture.name=name ? name : ""; textures_.push_back(std::move(texture)); compiled_=false; return h;
}
FRDGTextureHandle FRDGBuilder::RegisterExternalTexture(FRHITexture* texture, const char* name)
{
    if (executed_) throw std::logic_error("RDG graph already executed");
    if (!texture) throw std::invalid_argument("RDG external texture is null");
    auto found=external_.find(texture); if (found!=external_.end()) return found->second;
    FRDGTextureHandle h{static_cast<std::uint32_t>(textures_.size())};
    FTexture entry; entry.desc=texture->Desc(); entry.name=name ? name : ""; entry.texture=texture; entry.external=true;
    textures_.push_back(std::move(entry)); external_.emplace(texture,h); compiled_=false; return h;
}
FRDGTextureHandle FRDGBuilder::FindExternalTexture(FRHITexture* texture) const
{
    auto found=external_.find(texture); return found==external_.end() ? FRDGTextureHandle{} : found->second;
}
void FRDGBuilder::QueueTextureExtraction(FRDGTextureHandle handle, FRHITexture** output)
{
    if (executed_) throw std::logic_error("RDG graph already executed"); Validate(handle);
    if (!output) throw std::invalid_argument("RDG extraction output is null");
    *output=nullptr; extractions_.push_back({handle,output}); textures_[handle.index].extracted=true; compiled_=false;
}
void FRDGBuilder::Compile()
{
    live_.assign(passes_.size(),false); std::vector<bool> needed(textures_.size(),false);
    for (const auto& e:extractions_) needed[e.handle.index]=true;
    for (std::size_t i=passes_.size();i>0;--i) {
        const auto& pass=*passes_[i-1]; bool keep=HasRDGFlag(pass.Flags(),ERDGPassFlags::NeverCull);
        for (const auto& a:pass.Accesses()) { Validate(a.texture); if (IsWrite(a.access) && (needed[a.texture.index] || textures_[a.texture.index].external)) keep=true; }
        if (!keep) continue; live_[i-1]=true;
        for (const auto& a:pass.Accesses()) if (IsWrite(a.access)) needed[a.texture.index]=false;
        for (const auto& a:pass.Accesses()) if (IsRead(a.access) || (IsWrite(a.access) && a.load==ERHILoadOp::Load)) needed[a.texture.index]=true;
    }
    for (auto& t:textures_) { t.first=-1; t.last=-1; }
    for (std::size_t i=0;i<passes_.size();++i) if (live_[i]) for (const auto& a:passes_[i]->Accesses()) {
        auto& t=textures_[a.texture.index]; if (t.first<0) t.first=static_cast<int>(i); t.last=static_cast<int>(i);
    }
    std::ostringstream out; out << "Passes:\n";
    for (std::size_t i=0;i<passes_.size();++i) out << i << " " << passes_[i]->Name() << (live_[i] ? " live" : " culled") << "\n";
    out << "Resources:\n"; for (const auto& t:textures_) out << t.name << " first=" << t.first << " last=" << t.last << (t.external ? " external" : " transient") << (t.extracted ? " extracted" : "") << "\n";
    out << "Transitions:\n"; std::vector<int> previous(textures_.size(),-1);
    for (std::size_t i=0;i<passes_.size();++i) if (live_[i]) for (const auto& a:passes_[i]->Accesses()) {
        auto& prev=previous[a.texture.index]; const int next=static_cast<int>(a.access);
        if (prev!=next) out << textures_[a.texture.index].name << " " << (prev<0 ? "None" : AccessName(static_cast<ERDGAccess>(prev))) << " -> " << AccessName(a.access) << " @ " << passes_[i]->Name() << "\n";
        prev=next;
    }
    dump_=out.str(); compiled_=true;
}
FRHITexture* FRDGBuilder::GetTexture(FRDGTextureHandle handle) const { Validate(handle); return textures_[handle.index].texture; }
std::string FRDGBuilder::Dump() const { if (!compiled_) const_cast<FRDGBuilder*>(this)->Compile(); return dump_; }
void FRDGBuilder::Execute(const std::function<std::unique_ptr<FRHICommandList>()>& open)
{
    if (executed_) throw std::logic_error("RDG graph already executed");
    if (device_.ContextGeneration()!=generation_) throw std::runtime_error("RDG context changed before execute");
    if (!compiled_) Compile(); executed_=true;
    std::unique_ptr<FRHICommandList> commands;
    try {
        for (std::size_t i=0;i<passes_.size();++i) {
            if (!live_[i]) continue;
            for (auto& t:textures_) if (!t.external && t.first==static_cast<int>(i)) {
                t.texture=pool_.Acquire(device_,t.desc); t.acquired=true;
                if (t.extracted) { pool_.PinExtraction(t.texture); t.pinned=true; }
            }
            auto& pass=*passes_[i];
            if (HasRDGFlag(pass.Flags(),ERDGPassFlags::NoCommandList)) { commands.reset(); pass.Execute(nullptr); }
            else {
                if (!commands) { if (!open) throw std::invalid_argument("RDG command-list factory missing"); commands=open(); if (!commands) throw std::runtime_error("RDG command-list factory failed"); }
                const bool raster=HasRDGFlag(pass.Flags(),ERDGPassFlags::Raster);
                if (raster) {
                    FRHIRenderPassDesc desc;
                    for (const auto& a:pass.Accesses()) {
                        auto& t=textures_[a.texture.index];
                        if (!t.texture) throw std::runtime_error("RDG attachment unavailable");
                        if (a.access==ERDGAccess::Write) { FRHIColorAttachment c; c.texture=t.texture; c.load=a.load; c.store=a.store; c.clear=a.clear; c.clearUnsigned=a.clearUnsigned; desc.colors.push_back(c); }
                        else if (a.access==ERDGAccess::DepthRead || a.access==ERDGAccess::DepthWrite) { desc.depth.texture=t.texture; desc.depth.load=a.load; desc.depth.store=a.store; desc.depth.clearDepth=a.clearDepth; }
                        else continue;
                        if (!desc.width) { desc.width=t.desc.width; desc.height=t.desc.height; }
                    }
                    commands->BeginRenderPass(desc);
                }
                try { pass.Execute(commands.get()); } catch (...) { if (raster) commands->EndRenderPass(); throw; }
                if (raster) commands->EndRenderPass();
            }
            for (auto& t:textures_) if (!t.external && t.last==static_cast<int>(i) && !t.extracted) {
                pool_.Release(t.texture); t.texture=nullptr; t.acquired=false;
            }
        }
        commands.reset();
        for (const auto& e:extractions_) {
            auto& t=textures_[e.handle.index]; if (!t.texture) throw std::runtime_error("RDG extraction has no live resource"); *e.output=t.texture;
        }
        for (auto& t:textures_) if (!t.external && t.extracted && t.acquired) { pool_.Release(t.texture); t.acquired=false; }
    } catch (...) {
        commands.reset(); for (auto& t:textures_) if (!t.external && t.acquired) {
            if (t.pinned) { pool_.ReleaseExtraction(t.texture); t.pinned=false; }
            pool_.Release(t.texture); t.texture=nullptr; t.acquired=false;
        }
        for (auto& e:extractions_) *e.output=nullptr; throw;
    }
}
