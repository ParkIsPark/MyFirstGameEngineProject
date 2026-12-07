#pragma once
#include "FRenderQuality.h"
class FRenderQualityCVars {
public:
    static void Register(const char* profile);
    static FRenderQuality Read(const char* profile);
    static void Write(const char* profile, const FRenderQuality& quality);
};
