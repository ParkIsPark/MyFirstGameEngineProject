#ifndef BRDF_GLSL
#define BRDF_GLSL

const float BRDF_PI = 3.141592653589793;
const float BRDF_MIN_ROUGHNESS = 0.045;

float BlinnLobe(float NoH, float exponent)
{
    return exponent == 0.0 ? 1.0 : pow(clamp(NoH, 0.0, 1.0), exponent);
}

float D_Blinn(float NoH, float roughness)
{
    float r = clamp(roughness, BRDF_MIN_ROUGHNESS, 1.0);
    float r2 = r * r;
    return BlinnLobe(NoH, 2.0 / r2 - 2.0) / (BRDF_PI * r2);
}

float D_GGX(float NoH, float roughness)
{
    float r = clamp(roughness, BRDF_MIN_ROUGHNESS, 1.0);
    float r2 = r * r;
    float cosine = clamp(NoH, 0.0, 1.0);
    float denominator = cosine * cosine * (r2 - 1.0) + 1.0;
    return r2 / (BRDF_PI * denominator * denominator);
}

float G_CookTorrance(float NoH, float NoV, float NoL, float VoH)
{
    // The geometric term is zero outside the lit and visible hemisphere or
    // for a degenerate half vector. Check before dividing by VoH.
    if (NoV <= 0.0 || NoL <= 0.0 || VoH <= 1.0e-6) return 0.0;
    return clamp(2.0 * NoH * min(NoV, NoL) / VoH, 0.0, 1.0);
}

vec3 F_Schlick(vec3 F0, float VoH)
{
    float grazing = 1.0 - VoH;
    float grazing2 = grazing * grazing;
    return F0 + (1.0 - F0) * (grazing2 * grazing2 * grazing);
}

#endif
