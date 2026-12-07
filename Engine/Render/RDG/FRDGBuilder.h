#pragma once
#include "RenderGraphPass.h"
#include "FRDGResourcePool.h"
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

class FRDGBuilder {
public:
    FRDGBuilder(FRHIDevice& device, FRDGResourcePool& pool, std::uint64_t contextGeneration);
    FRDGTextureHandle CreateTexture(const FRHITextureDesc& desc, const char* name);
    FRDGTextureHandle RegisterExternalTexture(FRHITexture* texture, const char* name,
        ERHIAccess initial = ERHIAccess::Undefined, ERHIAccess final = ERHIAccess::Undefined);
    FRDGTextureHandle FindExternalTexture(FRHITexture* texture) const;
    void QueueTextureExtraction(FRDGTextureHandle, FRHITexture** out);
    template<class P, class L> FRDGPass* AddPass(const char* name, const P* params, ERDGPassFlags flags, L&& lambda) {
        using F = std::decay_t<L>;
        static_assert(!std::is_lvalue_reference_v<L>, "RDG pass callable must be supplied as a value");
        static_assert(std::is_copy_constructible_v<F>, "RDG callable must be value-copyable");
        static_assert(std::is_invocable_v<F&,FRHICommandList&> || std::is_invocable_v<F&>, "invalid RDG callable");
        if (!params) throw std::invalid_argument("RDG pass parameters are null");
        if (executed_) throw std::logic_error("RDG graph already executed");
        constexpr bool takesCommands = std::is_invocable_v<F&,FRHICommandList&>;
        if (takesCommands == HasRDGFlag(flags,ERDGPassFlags::NoCommandList) ||
            (HasRDGFlag(flags,ERDGPassFlags::Raster) && HasRDGFlag(flags,ERDGPassFlags::NoCommandList)))
            throw std::invalid_argument("RDG pass flags do not match callable");
        auto pass=std::make_unique<TRDGLambdaPass<P,F>>(name ? name : "", *params, flags, std::forward<L>(lambda));
        FRDGPass* result=pass.get(); passes_.push_back(std::move(pass)); compiled_=false; return result;
    }
    void Execute(const std::function<std::unique_ptr<FRHICommandList>()>& openCommandList);
    std::string Dump() const;
    FRHITexture* GetTexture(FRDGTextureHandle) const;
private:
    struct FTexture {
        FRHITextureDesc desc; std::string name; FRHITexture* texture = nullptr;
        bool external = false, extracted = false, acquired = false, pinned = false;
        ERHIAccess initial = ERHIAccess::Undefined, final = ERHIAccess::Undefined;
        int first = -1, last = -1;
    };
    struct FExtraction { FRDGTextureHandle handle; FRHITexture** output; };
    struct FTransition { std::uint32_t texture; ERHIAccess before, after; };
    void Validate(FRDGTextureHandle) const;
    void Compile();
    FRHIDevice& device_; FRDGResourcePool& pool_; std::uint64_t generation_;
    std::vector<FTexture> textures_; std::vector<std::unique_ptr<FRDGPass>> passes_;
    std::unordered_map<FRHITexture*,FRDGTextureHandle> external_;
    std::vector<FExtraction> extractions_; std::vector<bool> live_;
    std::vector<std::vector<FTransition>> transitions_, finalTransitions_;
    std::string dump_; bool compiled_=false, executed_=false;
};
