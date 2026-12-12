#ifndef ENVIRONMENT_LIGHTING_GLSL
#define ENVIRONMENT_LIGHTING_GLSL

uniform samplerCube uIrradiance;
uniform samplerCube uPrefilteredEnvironment;
uniform sampler2D uBRDFLUT;

vec3 unfilteredSkySpecularWeight(PbrMaterial material, float NoV)
{
    return pbrReflectionBlend(material, 1.0) * pbrMirrorWeight(material, NoV);
}

vec3 iblDiffuse(PbrMaterial material, vec3 N)
{
    return textureLod(uIrradiance, N, 0.0).rgb * material.ka;
}

vec3 iblSpecular(PbrMaterial material, vec3 N, vec3 V)
{
    float NoV = clamp(dot(N, V), 0.0, 1.0);
    float lastMip = float(textureQueryLevels(uPrefilteredEnvironment) - 1);
    vec3 prefiltered = textureLod(uPrefilteredEnvironment, reflect(-V, N),
                                  material.roughness * lastMip).rgb;
    vec2 brdf = textureLod(uBRDFLUT, vec2(NoV, material.roughness), 0.0).rg;
    return prefiltered * (material.f0 * brdf.x + brdf.y) * material.microOcclusion;
}

#endif
