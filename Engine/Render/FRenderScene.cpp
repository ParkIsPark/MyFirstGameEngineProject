#include "FRenderScene.h"
#include "FScene.h"
#include "FSceneView.h"
#include "FPrimitiveSceneProxy.h"

#include "AActor.h"
#include "ACamera.h"
#include "ALight.h"
#include "EnvironmentLightComponent.h"
#include "Material.h"
#include "PointLightComponent.h"
#include "UMesh.h"
#include "UMeshComponent.h"
#include "UScene.h"
#include "UWorld.h"

#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace
{
ERenderShadingModel ResolveShadingModel(int value)
{
    if (value <= 0) return ERenderShadingModel::Flat;
    if (value == 1) return ERenderShadingModel::Gouraud;
    return ERenderShadingModel::Phong;
}

FResolvedRenderMaterial ResolveMaterial(const Material& material)
{
    FResolvedRenderMaterial result;
    result.source = &material;
    result.ambient = material.ka;
    result.albedo = material.kd;
    result.specularColor = material.ks;
    result.emissive = material.emissive;
    result.shininess = material.shininess;
    result.mirrorFactor = std::max(material.km.x, std::max(material.km.y, material.km.z));
    Material optics;
    optics.blendMode = material.blendMode;
    optics.opacity = material.opacity;
    optics.refraction = material.refraction;
    optics.transmittanceColor = material.transmittanceColor;
    optics.transmittanceDistance = material.transmittanceDistance;
    optics.castRayTracedShadows = material.castRayTracedShadows;
    optics.SanitizeOptics();
    result.blendMode = optics.blendMode;
    result.opacity = optics.opacity;
    result.refraction = optics.refraction;
    result.transmittanceColor = optics.transmittanceColor;
    result.transmittanceDistance = optics.transmittanceDistance;
    result.castRayTracedShadows = optics.castRayTracedShadows;
    result.runtimeRevision = material.RuntimeRevision();
    result.diffuseTexturePath = material.diffuseTexPath;
    return result;
}
} // namespace

FRenderMeshInstance MakeRenderMeshSnapshot(const UMeshComponent& component)
{
    FRenderMeshInstance instance;
    instance.mesh = component.mesh;
    if (!component.mesh) return instance;
    if (const Material* material = component.EffectiveOverride()) {
        instance.materialOverride = ResolveMaterial(*material);
        instance.materialOverrideKind = component.sharedMaterial ? ERenderMaterialOverrideKind::SharedMaterial : ERenderMaterialOverrideKind::ComponentOverride;
    }
    if (component.mesh->materials.empty()) instance.materialSlots.push_back(ResolveMaterial(component.mesh->material));
    else for (const Material& material : component.mesh->materials) instance.materialSlots.push_back(ResolveMaterial(material));
    instance.triangleMaterialSlots = &component.mesh->triMaterial;
    instance.triangleMaterialSlotCount = component.mesh->triMaterial.size();
    instance.uvTiling = component.uvTiling;
    return instance;
}

FRenderScene ExtractRenderScene(const UWorld& world, const ACamera& camera, const FSceneViewOptions* viewOptions)
{
    FRenderScene result;
    result.camera.eye = camera.eye;
    result.camera.right = camera.u;
    result.camera.up = camera.v;
    result.camera.backward = camera.w;
    result.camera.left = camera.l;
    result.camera.rightPlane = camera.r;
    result.camera.bottom = camera.b;
    result.camera.top = camera.t;
    result.camera.nearDistance = camera.d;
    result.camera.fovDegrees = camera.fov;

    const UScene& scene = world.GetScene();
    result.environment.skyPath = scene.skyHDRI;
    const ERenderShadingModel shading = ResolveShadingModel(scene.shadingModel);
    result.shadingModel = shading;
    std::unordered_map<const Material*, std::uint32_t> materialIdentities;
    std::uint32_t nextMaterialIdentity = 1;
    std::uint32_t nextObjectIdentity = 1;
    bool environmentPropertiesResolved = false;
    bool actorSkyResolved = false;

    auto appendMesh = [&](FRenderMeshInstance instance, const glm::mat4& transform, const glm::mat3& normal) {
        auto identityFor = [&](const FResolvedRenderMaterial& material) {
            auto inserted = materialIdentities.emplace(material.source, nextMaterialIdentity);
            if (inserted.second) { result.materialsByIdentity.push_back(material); ++nextMaterialIdentity; }
            return inserted.first->second;
        };
        instance.modelTransform = transform;
        instance.normalTransform = normal;
        if (instance.materialOverride) instance.materialOverrideIdentity = identityFor(*instance.materialOverride);
        instance.materialSlotIdentities.clear();
        for (const auto& slot : instance.materialSlots) instance.materialSlotIdentities.push_back(identityFor(slot));
        instance.shadingModel = shading;
        instance.objectIdentity = nextObjectIdentity++;
        result.meshes.push_back(std::move(instance));
    };
    if (const FScene* renderScene = world.GetRenderScene()) {
        for (size_t i = 0; i < renderScene->Proxies.size(); ++i) {
            const auto* proxy = static_cast<const FMeshSceneProxy*>(renderScene->Proxies[i]);
            if (!viewOptions || !viewOptions->hiddenActors.count(proxy->Owner))
                appendMesh(proxy->Snapshot, renderScene->PrimitiveTransforms[i], renderScene->NormalTransforms[i]);
        }
    }
    for (const AActor* actor : scene.Actors)
    {
        if (!actor) continue;
        const UMeshComponent* component = actor->mesh;
        if (!world.GetRenderScene() && component && component->mesh &&
            (!viewOptions || !viewOptions->hiddenActors.count(actor))) {
            const glm::mat4 transform = component->GetWorldMatrix();
            const glm::mat3 model3(transform);
            const float determinant = glm::determinant(model3);
            appendMesh(MakeRenderMeshSnapshot(*component), transform,
                std::abs(determinant) > 0.000001f ? glm::transpose(glm::inverse(model3)) : glm::mat3(1.0f));
        }

        if (viewOptions && viewOptions->hiddenActors.count(actor)) continue;
        const ALight* light = dynamic_cast<const ALight*>(actor);
        if (!light || !light->lightComp) continue;
        if (const auto* point = dynamic_cast<const PointLightComponent*>(light->lightComp))
        {
            FRenderPointLight renderLight;
            renderLight.worldPosition = point->GetWorldLocation();
            renderLight.sourceIntensity = point->LightColor * point->LightIntensity;
            result.pointLights.push_back(renderLight);
        }
        else
        {
            if (const auto* environment = dynamic_cast<const EnvironmentLightComponent*>(light->lightComp))
            {
                // The first Environment Light supplies lighting/gradient values,
                // while the first non-empty actor sky path overrides scene sky.
                // These were separate legacy traversals and may select different
                // environment actors.
                if (!environmentPropertiesResolved)
                {
                    result.environment.tint = environment->LightColor * environment->LightIntensity;
                    result.environment.horizon = environment->horizonColor;
                    result.environment.zenith = environment->zenithColor;
                    result.environment.exponent = environment->skyExp;
                    environmentPropertiesResolved = true;
                }
                if (!actorSkyResolved && !environment->skyTexPath.empty())
                {
                    result.environment.skyPath = environment->skyTexPath;
                    actorSkyResolved = true;
                }
            }
        }
    }

    // Preserve the existing Editor/Game Hybrid fallback. The transitional CPU
    // raster executor retains its historical (-4,4,-3) internal default until
    // hardware raster lighting replaces it in Task 8.
    if (result.pointLights.empty())
    {
        result.usesDefaultPointLight = true;
        FRenderPointLight renderLight;
        renderLight.worldPosition = glm::vec3(6.0f, 8.0f, 2.0f);
        renderLight.sourceIntensity = glm::vec3(1.0f);
        result.pointLights.push_back(renderLight);
    }
    return result;
}
