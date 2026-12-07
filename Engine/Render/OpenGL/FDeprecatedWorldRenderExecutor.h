#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#pragma once

#include "FRenderFeatures.h"
#include "FSceneRenderer.h"

#include <cstdint>
#include <memory>

struct FDeprecatedWorldRenderExecutorStats
{
    std::uint64_t initializationAttempts = 0;
    std::uint64_t initializations = 0;
    std::uint64_t executions = 0;
    std::uint64_t shutdowns = 0;
};

class IDeprecatedWorldRenderExecutor : public IWorldRenderExecutor
{
public:
    bool Execute(const FWorldRenderRequest& request) final;
    virtual bool Ready() const noexcept = 0;
    virtual ELegacyRendererOverride OverrideKind() const noexcept = 0;
    virtual const FDeprecatedWorldRenderExecutorStats& LifecycleStats()
        const noexcept = 0;
protected:
    virtual bool ExecuteBound(const FWorldRenderRequest& request) = 0;
};

// Developer-only seam for the retained educational whole-frame renderers.
// Normal Editor/Game rendering never includes or calls this factory.
std::unique_ptr<IDeprecatedWorldRenderExecutor> CreateDeprecatedWorldRenderExecutor(
    ELegacyRendererOverride overrideKind);

#endif // ENGINE_WITH_GL
