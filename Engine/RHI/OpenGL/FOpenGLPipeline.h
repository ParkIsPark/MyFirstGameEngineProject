#pragma once
#include "RHIResources.h"
#include <string>
#include <memory>

class FOpenGLPipeline final : public FRHIGraphicsPipeline
{
public:
    FOpenGLPipeline(std::shared_ptr<unsigned> program, std::uint64_t generation, const FRHIGraphicsPipelineDesc& desc);
    ~FOpenGLPipeline() override;
    int UniformLocation(const char*) const override;
    unsigned NativeHandle() const override { return program; }
    std::shared_ptr<unsigned> owner;
    unsigned program;
    std::uint64_t generation;
    FRHIGraphicsPipelineDesc desc;
    std::string vertex, geometry, fragment;
};
