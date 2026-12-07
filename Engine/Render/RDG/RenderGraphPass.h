#pragma once
#include "RenderGraphResources.h"
#include "FRHICommandList.h"
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

class FRDGPass {
public:
    FRDGPass(std::string name, ERDGPassFlags flags, std::vector<FRDGPassAccess> accesses)
        : name_(std::move(name)), flags_(flags), accesses_(std::move(accesses)) {}
    virtual ~FRDGPass() = default;
    virtual void Execute(FRHICommandList*) = 0;
    const std::string& Name() const { return name_; }
    ERDGPassFlags Flags() const { return flags_; }
    const std::vector<FRDGPassAccess>& Accesses() const { return accesses_; }
private:
    std::string name_; ERDGPassFlags flags_; std::vector<FRDGPassAccess> accesses_;
};
template<class P, class L> class TRDGLambdaPass final : public FRDGPass {
public:
    TRDGLambdaPass(std::string name, const P& params, ERDGPassFlags flags, L&& lambda)
        : FRDGPass(std::move(name),flags,params.accesses), params_(params), lambda_(std::move(lambda)) {}
    void Execute(FRHICommandList* commands) override {
        if constexpr (std::is_invocable_v<L&, FRHICommandList&>) {
            if (!commands) throw std::logic_error("RDG pass requires a command list");
            lambda_(*commands);
        } else if constexpr (std::is_invocable_v<L&>) {
            if (commands) throw std::logic_error("RDG no-command pass has a command list");
            lambda_();
        }
    }
private:
    P params_; L lambda_;
};
