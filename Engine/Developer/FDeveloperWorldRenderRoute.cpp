#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include "FDeveloperWorldRenderRoute.h"
#include "../Render/OpenGL/FDeprecatedWorldRenderExecutor.h"
#include "../Render/RenderCommand.h"
#include "../World/UWorld.h"

namespace {
class FDeveloperWorldRenderRoute final : public IDeveloperRenderRoute
{
public:
    explicit FDeveloperWorldRenderRoute(std::unique_ptr<IDeprecatedWorldRenderExecutor> executor)
        : kind_(executor->OverrideKind()), executor_(executor.get()), renderer_(std::move(executor)) {}
    ~FDeveloperWorldRenderRoute() override { Shutdown(); }
    ELegacyRendererOverride OverrideKind() const noexcept override { return kind_; }
    bool Init() override
    {
        renderer_.Init();
        PublishLifecycleStats();
        if (executor_->Ready()) return true;
        renderer_.Shutdown();
        PublishLifecycleStats();
        return false;
    }
    FDeveloperRouteStats Stats() const noexcept override
    {
        std::lock_guard<std::mutex> lock(statsMutex_);
        return publishedStats_;
    }
    void Shutdown() noexcept override { renderer_.Shutdown(); PublishLifecycleStats(); }
    bool Render(const FDeveloperRenderFrame& frame) override
    {
        if (!frame.world || !frame.camera || !frame.target || !frame.features || !frame.quality || !frame.backend) return false;
        FSceneRenderFrameInputs inputs;
        inputs.target=frame.target; inputs.features=*frame.features; inputs.quality=*frame.quality;
        inputs.backendSelection=*frame.backend; inputs.expectedContextGeneration=frame.contextGeneration;
        inputs.shadingModel=frame.shadingModel; inputs.developerRoute=kind_;
        auto packet=renderer_.BuildFrame(*frame.world,*frame.camera,inputs);
        packet.result=std::make_shared<bool>(false); const auto result=packet.result;
        auto* scene=frame.world->GetRenderScene();
        EnqueueRenderCommand("DrawDeveloperScene", [this, scene, packet=std::move(packet)] {
            renderer_.RenderFrame_RenderThread(scene,packet);
            PublishLifecycleStats();
        });
        FlushRenderingCommands();
        return *result;
    }
private:
    void PublishLifecycleStats() noexcept {
        const auto& stats=executor_->LifecycleStats();
        const FDeveloperRouteStats snapshot{stats.initializationAttempts,stats.initializations,stats.executions,stats.shutdowns};
        std::lock_guard<std::mutex> lock(statsMutex_);
        publishedStats_ = snapshot;
    }
    const ELegacyRendererOverride kind_;
    // Borrowed from renderer_, whose executor ownership outlives this pointer.
    const IDeprecatedWorldRenderExecutor* executor_;
    FSceneRenderer renderer_;
    mutable std::mutex statsMutex_;
    FDeveloperRouteStats publishedStats_{};
};
}
std::unique_ptr<IDeveloperRenderRoute> CreateDeveloperWorldRenderRoute(ELegacyRendererOverride kind)
{
    auto executor=CreateDeprecatedWorldRenderExecutor(kind);
    if (!executor) return nullptr;
    return std::make_unique<FDeveloperWorldRenderRoute>(std::move(executor));
}

#else
#include "FDeveloperWorldRenderRoute.h"
#include <cstdio>
std::unique_ptr<IDeveloperRenderRoute> CreateDeveloperWorldRenderRoute(ELegacyRendererOverride kind)
{
    if (kind != ELegacyRendererOverride::None) std::fprintf(stderr, "[Developer Settings] OpenGL RHI not built (EngineWithGL=false); only None is available.\n");
    return {};
}
#endif
