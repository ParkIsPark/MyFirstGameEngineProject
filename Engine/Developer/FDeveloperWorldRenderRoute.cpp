#include "FDeveloperWorldRenderRoute.h"
#include <cstdio>
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
std::unique_ptr<IDeveloperRenderRoute> CreateOpenGLDeveloperWorldRenderRoute(ELegacyRendererOverride kind);
#endif
std::unique_ptr<IDeveloperRenderRoute> CreateDeveloperWorldRenderRoute(ELegacyRendererOverride kind)
{
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
    return CreateOpenGLDeveloperWorldRenderRoute(kind);
#else
    if (kind != ELegacyRendererOverride::None) std::fprintf(stderr, "[Developer Settings] OpenGL RHI not built (EngineWithGL=false); only None is available.\n");
    return {};
#endif
}
