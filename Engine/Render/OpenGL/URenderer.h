#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#pragma once
#include <vector>

#include "URasterizer.h"
#include "UFrameBuffer.h"
#include "UGBuffer.h"
#include "ThreadPool.h"
#include "FRenderShowFlag.h"
#include "FFeatureLifecycle.h"

class UWorld;
class UScene;
class ACamera;
class USkyHDRI;
struct FRenderScene;

// Top-level render mode. CPU-only ray tracing was removed (page 1), so the
// modes are: rasterizer (CPU primary visibility), pure GPU ray trace, and the
// hybrid (CPU raster G-buffer -> GPU shadow/reflection).
enum class ERenderMode { RasterOnly, GPURayTrace, Hybrid };

// A frame is a sequence of these stages. Used both as the execution plan and
// as the dispatch record for testing (Plan() is pure / GL-free).
enum class ERenderStage { Raster, GBuffer, Upload, GPUShadow, GPURayTrace };

// ---------------------------------------------------------------------------
// URenderer (page 4) — deprecated-only educational/regression whole-frame
// infrastructure retained for compatibility. Normal Editor/Game rendering uses
// FSceneRenderer's hardware raster plus optional ray-effects path. The legacy
// GPU shadow/reflection pass uses a fragment shader (#version 330), so no GL 4.3
// is assumed on the target machine.
// ---------------------------------------------------------------------------
class URenderer
{
public:
    // Pure dispatch plan for a mode (no GL) -- the ordered stage list.
    static std::vector<ERenderStage> Plan(ERenderMode mode);

    void Render(UWorld& world, ERenderMode mode);

    // CPU shaded raster (HW6 Q1-Q3): rasterize every actor's mesh with the
    // flag's shading model (Flat/Gouraud/Phong) + Blinn-Phong + gamma, writing
    // scene.outputImage. depthView -> grayscale depth instead.
    void RasterShaded(UWorld& world, const FRenderShowFlag& flag, const USkyHDRI* sky = nullptr);
    // Narrow compatibility sink used only by the deprecated software executor.
    // The common request remains a value snapshot and never exposes UScene/world.
    ENGINE_DEPRECATED("Use hardware raster rendering through FSceneRenderer instead.")
    const std::vector<float>& RasterShadedLegacyOutput(
        const FRenderScene& renderScene, int width, int height,
        const FRenderShowFlag& flag, const USkyHDRI* sky = nullptr);

    // Last executed plan, for logging / dispatch tests.
    const std::vector<ERenderStage>& LastPlan() const { return lastPlan_; }

    UFrameBuffer& FrameBuffer() { return fb_; }
    UGBuffer&     GBuffer()     { return gbuffer_; }

private:
    // CPU primary visibility of every actor's mesh -> outputImage (flat albedo).
    void RasterWorld (UScene& scene, const ACamera& cam, int nx, int ny);
    // CPU primary visibility -> G-buffer (world pos / normal / albedo / depth).
    void GBufferWorld(UScene& scene, const ACamera& cam, int nx, int ny);

    URasterizer  raster_;
    UFrameBuffer fb_;
    UGBuffer     gbuffer_;
    ThreadPool   pool_;                       // worker pool for the lit shading pass
    std::vector<UFrameBuffer> rasterParts_;   // per-thread targets for parallel RasterShaded
    std::vector<float> legacyOutputImage_;
    std::vector<ERenderStage> lastPlan_;

public:
    bool multithread = true;                  // toggle for the single-vs-MT test
};

#endif // ENGINE_WITH_GL
