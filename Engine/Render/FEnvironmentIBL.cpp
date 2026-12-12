#include "FEnvironmentIBL.h"

#include "FGlobalShaderMap.h"
#include "FRenderScene.h"
#include "FRHICommandList.h"
#include "FRHIDevice.h"

#include <algorithm>

namespace
{
constexpr unsigned IrradianceSize = 32;
constexpr unsigned PrefilteredMipCount = 8; // 128 to 1, inclusive
constexpr unsigned PrefilteredSize = 1u << (PrefilteredMipCount - 1);
constexpr unsigned LookupSize = 128;
constexpr unsigned WorkgroupSize = 8;

unsigned Groups(unsigned size)
{
    return (size + WorkgroupSize - 1) / WorkgroupSize;
}

std::unique_ptr<FRHITexture> CreateIBLTexture(FRHIDevice& device, unsigned size, bool cube, bool mipChain)
{
    FRHITextureDesc desc;
    desc.width = desc.height = size;
    desc.cube = cube;
    desc.storage = true;
    desc.generateMipmaps = mipChain;
    desc.format = ERHIPixelFormat::RGBA16F;
    desc.minFilter = mipChain ? ERHITextureFilter::LinearMipmapLinear : ERHITextureFilter::Linear;
    desc.magFilter = ERHITextureFilter::Linear;
    return device.CreateTexture(desc);
}
}

void FEnvironmentIBL::SetSource(std::uint64_t worldId, const FRHITexture* hdri,
                                const FRenderEnvironment& environment)
{
    const auto sourceId = hdri ? hdri->ResourceId() : 0;
    const float exponent = (std::max)(environment.exponent, 0.01f);
    if (worldId == worldId_ && sourceId == sourceId_ &&
        (hdri || (horizon_ == environment.horizon && zenith_ == environment.zenith && exponent_ == exponent))) return;

    irradiance_.reset();
    prefiltered_.reset();
    worldId_ = worldId;
    sourceId_ = sourceId;
    horizon_ = environment.horizon;
    zenith_ = environment.zenith;
    exponent_ = exponent;
}

bool FEnvironmentIBL::Prepare(FRHIDevice& device, FRHICommandList& commands,
                              const FRHITexture* hdri, std::string& diagnostic)
{
    diagnostic.clear();
    if (prefiltered_) return true;

    static const bool registered = [] {
        RegisterLazyComputeShader("EnvironmentIBL");
        RegisterLazyComputeShader("IntegrateBRDF");
        return true;
    }();
    (void)registered;
    auto* map = device.GlobalShaderMap();
    if (!map) { diagnostic = "IBL shader map unavailable"; return false; }
    auto* bake = map->FindCompute("EnvironmentIBL", 0, diagnostic);
    if (!bake) return false;
    const auto check = [&](const char* context) {
        if (!commands.CheckError(context, diagnostic)) return false;
        diagnostic = context;
        return false;
    };

    if (!brdfLUT_) {
        auto* integrate = map->FindCompute("IntegrateBRDF", 0, diagnostic);
        if (!integrate) return false;
        auto lut = CreateIBLTexture(device, LookupSize, false, false);
        if (!lut) { diagnostic = "BRDF LUT allocation failed"; return false; }
        if (!commands.SetComputeShader(*integrate) || !commands.SetStorageImage("oLUT", *lut) ||
            !commands.Dispatch(Groups(LookupSize), Groups(LookupSize), 1))
            return check("BRDF LUT dispatch failed");
        commands.Transition(*lut, ERHIAccess::ShaderWrite, ERHIAccess::ShaderRead);
        if (!commands.CheckError("BRDF LUT transition", diagnostic)) return false;
        brdfLUT_ = std::move(lut);
    }

    auto irradiance = CreateIBLTexture(device, IrradianceSize, true, false);
    auto prefiltered = CreateIBLTexture(device, PrefilteredSize, true, true);
    if (!irradiance || !prefiltered) { diagnostic = "IBL cubemap allocation failed"; return false; }
    if (!commands.SetComputeShader(*bake)) return check("IBL compute shader binding failed");
    if (hdri) commands.SetTexture(static_cast<unsigned>(bake->TextureUnit("uSky")), *hdri);
    commands.SetUniform(bake->UniformLocation("uHasHDRI"), int(hdri != nullptr));
    commands.SetUniform(bake->UniformLocation("uHorizon"), horizon_);
    commands.SetUniform(bake->UniformLocation("uZenith"), zenith_);
    commands.SetUniform(bake->UniformLocation("uExponent"), exponent_);
    const int diffuseLocation = bake->UniformLocation("uDiffuse");
    const int roughnessLocation = bake->UniformLocation("uRoughness");
    commands.SetUniform(diffuseLocation, 1);
    commands.SetUniform(roughnessLocation, 0.0f);
    if (!commands.SetStorageImage("oCube", *irradiance) ||
        !commands.Dispatch(Groups(IrradianceSize), Groups(IrradianceSize), 6))
        return check("IBL irradiance dispatch failed");

    commands.SetUniform(diffuseLocation, 0);
    for (unsigned mip = 0; mip < PrefilteredMipCount; ++mip) {
        const auto count = Groups(PrefilteredSize >> mip);
        commands.SetUniform(roughnessLocation, float(mip) / float(PrefilteredMipCount - 1));
        if (!commands.SetStorageImage("oCube", *prefiltered, mip) || !commands.Dispatch(count, count, 6))
            return check("IBL specular prefilter dispatch failed");
    }
    commands.Transition(*irradiance, ERHIAccess::ShaderWrite, ERHIAccess::ShaderRead);
    commands.Transition(*prefiltered, ERHIAccess::ShaderWrite, ERHIAccess::ShaderRead);
    if (!commands.CheckError("IBL cubemap transitions", diagnostic)) return false;
    irradiance_ = std::move(irradiance);
    prefiltered_ = std::move(prefiltered);
    return true;
}

FEnvironmentIBLTextures FEnvironmentIBL::Textures() const
{
    return {irradiance_.get(), prefiltered_.get(), brdfLUT_.get()};
}
