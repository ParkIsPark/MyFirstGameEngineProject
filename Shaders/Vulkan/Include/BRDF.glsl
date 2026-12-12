#ifndef BRDF_GLSL
#define BRDF_GLSL

const float BRDF_PI = 3.141592653589793;

float BlinnLobe(float NoH, float exponent)
{
    return exponent == 0.0 ? 1.0 : pow(NoH, exponent);
}

float D_Blinn(float NoH, float roughness)
{
    float r2 = roughness * roughness;
    return BlinnLobe(NoH, 2.0 / r2 - 2.0) / (BRDF_PI * r2);
}

float D_GGX(float NoH, float roughness)
{
    float r2 = roughness * roughness;
    float denominator = NoH * NoH * (r2 - 1.0) + 1.0;
    return r2 / (BRDF_PI * denominator * denominator);
}

float G_CookTorrance(float NoH, float NoV, float NoL, float VoH)
{
    return min(1.0, min(2.0 * NoH * NoV / VoH, 2.0 * NoH * NoL / VoH));
}

vec3 F_Schlick(vec3 F0, float VoH)
{
    float grazing = 1.0 - VoH;
    float grazing2 = grazing * grazing;
    return F0 + (1.0 - F0) * (grazing2 * grazing2 * grazing);
}

#endif
