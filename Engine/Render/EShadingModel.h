#pragma once

#include "FRenderOutputs.h"
#include <cstdio>

enum class EShadingModel { Flat, Gouraud, Phong };

inline void WarnOpenGLPbrFallback()
{
    static const int warned = std::fprintf(stderr, "[Renderer] warning: PBR unavailable on OpenGL, using Phong\n");
    (void)warned;
}

inline EShadingModel ResolveOpenGLShadingModel(ERenderShadingModel model)
{
    if (model == ERenderShadingModel::Flat) return EShadingModel::Flat;
    if (model == ERenderShadingModel::Gouraud) return EShadingModel::Gouraud;
    if (model == ERenderShadingModel::Pbr) WarnOpenGLPbrFallback();
    return EShadingModel::Phong;
}
