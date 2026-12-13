#pragma once
#include "RHIResources.h"
#include <string>
#include <memory>
#include <unordered_set>

class FOpenGLPipeline final : public FRHIGraphicsPipeline
{
public:
    FOpenGLPipeline(std::shared_ptr<unsigned> program, std::uint64_t generation, const FRHIGraphicsPipelineDesc& desc);
    ~FOpenGLPipeline() override;
    int UniformLocation(const char*) const override;
    unsigned NativeHandle() const override { return program; }
    std::shared_ptr<unsigned> owner;
    unsigned program;
    // A single std140 vec3 array, bound at UBO slot zero on demand.
    static constexpr int BlockArrayLocation = -2;
    unsigned arrayBuffer = 0;
    std::uint64_t generation;
    FRHIGraphicsPipelineDesc desc;
    std::string vertex, geometry, fragment, tessControl, tessEvaluation;
    std::unordered_set<std::string> warnedInactiveUniforms;
};
