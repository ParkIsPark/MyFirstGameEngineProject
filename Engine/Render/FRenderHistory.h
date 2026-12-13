#pragma once

#include "FRenderFeatures.h"
#include "FGraphicsCapabilities.h"

#include <cstdint>
#include <glm/glm.hpp>

struct FRenderQuality;
struct FRenderScene;

class FRHITexture;
struct FRenderCamera;

// Borrowed until this graph finishes. RDG pins the previous primary surfaces;
// reconstruction owns the filtered GI until after the next ray dispatch.
struct FRayHistoryView
{
    glm::mat4 viewProj{1.f};
    FRHITexture* depth = nullptr;
    FRHITexture* normal = nullptr;
    FRHITexture* identity = nullptr;
    FRHITexture* filteredGI = nullptr;

    bool HasSurface() const { return depth && normal && identity; }
    bool HasGI() const { return filteredGI && HasSurface(); }
};

bool IsRayCameraCut(const FRenderCamera& previous, const FRenderCamera& current);

struct FTemporalFrame
{
    std::uint64_t signature = 0;
    std::uint32_t frameIndex = 0;
    bool reset = true;
    // Independent from the wrapping shader-visible index. This is saturated
    // at the requested temporal cap and is the only source of averaging weight.
    std::uint32_t accumulatedFrames = 1;
    FRayHistoryView previous;
    std::uint32_t opticsFrameIndex = 0;
};

FTemporalFrame AdvanceTemporalFrame(const FTemporalFrame& current,
                                    std::uint32_t frameCap) noexcept;
unsigned TemporalHistorySlot(const FTemporalFrame& frame) noexcept;
int TemporalShaderFrameIndex(const FTemporalFrame& frame) noexcept;
float TemporalCurrentWeight(const FTemporalFrame& frame,
                            int temporalFrames) noexcept;

std::uint64_t BuildRenderHistorySignature(
    const FRenderScene& scene,
    const FRenderFeatures& features,
    const FRenderQuality& quality,
    int internalWidth,
    int internalHeight,
    ERayBackendKind backend,
    std::uint64_t contextGeneration,
    std::uint64_t environmentRevision);

class FTemporalSequence
{
public:
    FTemporalFrame Begin(std::uint64_t signature, std::uint32_t frameCap);
    void Reset() noexcept;

private:
    std::uint64_t signature_ = 0;
    std::uint32_t frameIndex_ = 0;
    std::uint32_t accumulatedFrames_ = 1;
    std::uint32_t frameCap_ = 0;
    bool valid_ = false;
};
