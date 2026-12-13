#pragma once
#include "FRenderFeatures.h"
#include <vector>
#include <algorithm>
#include <cmath>
enum class EExposureMethod { Manual, AutoHistogram };
enum class EPostProcessFilter { Negative, Grayscale, Threshold, Posterize, BoxBlur, GaussianBlur, Median, Sharpen, SobelEdge, Emboss };
enum class EPostProcessLocation { BeforeTonemap, AfterTonemap };
struct FPostProcessFilterSettings {
    EPostProcessFilter Type = EPostProcessFilter::Negative;
    EPostProcessLocation Location = EPostProcessLocation::BeforeTonemap;
    float Weight = 1.0f, Params = 0.0f;

    bool Enabled() const { return std::isfinite(Weight) && Weight > 0.f; }
    static constexpr float MaxRadius = 31.f; // UE default SM5: 32 unrolled samples.
    static float SafeRadius(float radius) {
        return std::isfinite(radius) ? std::clamp(radius, 0.00001f, MaxRadius) : 0.00001f;
    }
    float SafeParams() const {
        if (Type == EPostProcessFilter::GaussianBlur) return SafeRadius(Params);
        if (Type == EPostProcessFilter::Posterize) return std::isfinite(Params) ? std::clamp(Params, 1.f, 256.f) : 1.f;
        if (Type == EPostProcessFilter::Threshold) return std::isfinite(Params) ? std::clamp(Params, 0.f, 65504.f) : 0.5f;
        return 0.f;
    }
};
struct FPostProcessSettings {
    EExposureMethod ExposureMethod = EExposureMethod::Manual;
    float AutoExposureMinEV = -4.0f, AutoExposureMaxEV = 16.0f;
    float SpeedUp = 3.0f, SpeedDown = 1.0f;
    float BloomIntensity = 0.0f, BloomThreshold = 1.0f, BloomSize = 1.0f;
    float Contrast = 1.0f, Saturation = 1.0f, VignetteIntensity = 0.0f, VignetteRadius = 0.75f;
    bool bFXAA = false;
    std::vector<FPostProcessFilterSettings> Filters;
    bool bOverride_ExposureMethod = false, bOverride_ExposureBiasEV = false;
    bool bOverride_AutoExposureMinEV = false, bOverride_AutoExposureMaxEV = false;
    bool bOverride_SpeedUp = false, bOverride_SpeedDown = false;
    bool bOverride_BloomIntensity = false, bOverride_BloomThreshold = false, bOverride_BloomSize = false;
    bool bOverride_Contrast = false, bOverride_Saturation = false;
    bool bOverride_VignetteIntensity = false, bOverride_VignetteRadius = false;
    bool bOverride_bFXAA = false, bOverride_Filters = false;
    void SetExposureBiasEV(float value) { exposureBiasEV_ = value; bOverride_ExposureBiasEV = true; }
    float GetExposureBiasEV() const { return exposureBiasEV_; }
    bool HasExposureBiasEV() const { return bOverride_ExposureBiasEV; }
private:
    // An absent world value inherits the legacy project profile exposure.
    float exposureBiasEV_ = 0.0f;
};

// ---------------------------------------------------------------------------
// FRenderQuality — render-quality knobs shared by the editor viewport and the
// standalone game. The editor keeps two independent profiles (Editor vs Game)
// so the editing view and the played/built game can render differently; the
// profiles are written to Setting/RenderProfiles.ini; the game reads Game.
// ---------------------------------------------------------------------------
struct FRenderQuality
{
    int shadingModel = 2;
    FRenderFeatures features;
    int   ssaa            = 1;     // super-sample AA factor (1 or 2)
    float ambientStrength = 1.0f;  // environment ambient scale for raster surfaces and ray hits
    int   giSamples       = 4;     // hemisphere GI rays per pixel (0 = off)
    int   giBounces       = 1;     // 0 = AO/environment visibility; 1..4 = iterative diffuse bounces
    float giStrength      = 1.0f;  // GI brightness multiplier
    float reflStrength    = 1.0f;  // global mirror-reflection multiplier
    float shininess       = 32.0f; // RT specular Phong exponent
    int   shadowSamples   = 4;     // soft-shadow rays per light (1 = hard)
    int   shadowMapResolution = 1024;
    float shadowSoftness  = 0.05f; // penumbra radius
    float exposureEV      = 0.0f;  // presentation exposure in stops
    int   temporalFrames  = 32;    // maximum temporal accumulation frames
    float anisotropy      = 8.0f;  // requested texture anisotropy
    bool  depthView       = false; // editor-only visualization, explicit per request
};
