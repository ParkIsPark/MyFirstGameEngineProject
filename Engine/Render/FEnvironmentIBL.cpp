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

bool FEnvironmentIBL::SetSource(const FRHITexture* hdri, const FRenderEnvironment& environment)
{
    const auto sourceId = hdri ? hdri->ResourceId() : 0;
    const float exponent = (std::max)(environment.exponent, 0.01f);
    if (sourceId == sourceId_ &&
        (hdri || (horizon_ == environment.horizon && zenith_ == environment.zenith && exponent_ == exponent))) return false;

    ReleaseCubemaps();
    sourceId_ = sourceId;
    horizon_ = environment.horizon;
    zenith_ = environment.zenith;
    exponent_ = exponent;
    return true;
}

void FEnvironmentIBL::ReleaseCubemaps()
{
    releases_ += unsigned(bool(irradiance_)) + unsigned(bool(prefiltered_));
    irradiance_.reset();
    prefiltered_.reset();
}

void FEnvironmentIBL::Reset()
{
    ReleaseCubemaps();
    releases_ += unsigned(bool(brdfLUT_));
    brdfLUT_.reset();
    sourceId_ = 0;
}

bool FEnvironmentIBL::Prepare(FRHIDevice& device, FRHICommandList& commands,
                              const FRHITexture* hdri, std::string& diagnostic)
{
    diagnostic.clear();
    if (prefiltered_) return true;
    if (hdri && !hdri->Desc().generateMipmaps && (hdri->Desc().width > 1 || hdri->Desc().height > 1)) {
        diagnostic = "HDRI source mip chain unavailable";
        return false;
    }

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
        ++allocations_;
        if (!commands.SetComputeShader(*integrate) || !commands.SetStorageImage("oLUT", *lut) ||
            !commands.Dispatch(Groups(LookupSize), Groups(LookupSize), 1)) {
            ++releases_;
            return check("BRDF LUT dispatch failed");
        }
        commands.Transition(*lut, ERHIAccess::ShaderWrite, ERHIAccess::ShaderRead);
        if (!commands.CheckError("BRDF LUT transition", diagnostic)) { ++releases_; return false; }
        brdfLUT_ = std::move(lut);
    }

    auto irradiance = CreateIBLTexture(device, IrradianceSize, true, false);
    auto prefiltered = CreateIBLTexture(device, PrefilteredSize, true, true);
    const auto cubeAllocations = unsigned(bool(irradiance)) + unsigned(bool(prefiltered));
    allocations_ += cubeAllocations;
    const auto failCubes = [&](const char* context) {
        releases_ += cubeAllocations;
        return check(context);
    };
    if (!irradiance || !prefiltered) return failCubes("IBL cubemap allocation failed");
    if (!commands.SetComputeShader(*bake)) return failCubes("IBL compute shader binding failed");
    if (hdri) commands.SetTextureMinFilter(static_cast<unsigned>(bake->TextureUnit("uSky")), *hdri,
                                          ERHITextureFilter::LinearMipmapLinear);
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
        return failCubes("IBL irradiance dispatch failed");

    commands.SetUniform(diffuseLocation, 0);
    for (unsigned mip = 0; mip < PrefilteredMipCount; ++mip) {
        const auto count = Groups(PrefilteredSize >> mip);
        commands.SetUniform(roughnessLocation, float(mip) / float(PrefilteredMipCount - 1));
        if (!commands.SetStorageImage("oCube", *prefiltered, mip) || !commands.Dispatch(count, count, 6))
            return failCubes("IBL specular prefilter dispatch failed");
    }
    commands.Transition(*irradiance, ERHIAccess::ShaderWrite, ERHIAccess::ShaderRead);
    commands.Transition(*prefiltered, ERHIAccess::ShaderWrite, ERHIAccess::ShaderRead);
    if (!commands.CheckError("IBL cubemap transitions", diagnostic)) return failCubes("IBL cubemap transitions failed");
    irradiance_ = std::move(irradiance);
    prefiltered_ = std::move(prefiltered);
    return true;
}

FEnvironmentIBLTextures FEnvironmentIBL::Textures() const
{
    return {irradiance_.get(), prefiltered_.get(), brdfLUT_.get()};
}
