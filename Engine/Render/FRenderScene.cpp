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
#include "UDirectionalLightComponent.h"
#include "UMesh.h"
#include "UMeshComponent.h"
#include "UScene.h"
#include "UWorld.h"
#include "FTransform.h"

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
    if (value == 3) return ERenderShadingModel::Pbr;
    return ERenderShadingModel::Phong;
}

} // namespace

FResolvedRenderMaterial ResolveRenderMaterial(const Material& material)
{
    FResolvedRenderMaterial result;
    result.source = &material;
    result.baseColor = material.baseColor;
    result.metallic = material.metallic;
    result.roughness = material.roughness;
    result.ao = material.ao;
    result.microOcclusion = material.microOcclusion;
    result.emissive = material.emissive;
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
    result.twoSided = material.twoSided;
    result.runtimeRevision = material.RuntimeRevision();
    result.diffuseTexturePath = material.diffuseTexPath;
    return result;
}

namespace
{
void UpdateBounds(FRenderMeshInstance& instance)
{
    if (!instance.mesh) return;
    instance.boundsRevision = instance.mesh->GeometryRevision();
    instance.hasBounds = !instance.mesh->vertices.empty();
    if (!instance.hasBounds) return;
    instance.boundsMin = instance.boundsMax = instance.mesh->vertices.front().position;
    for (const auto& vertex : instance.mesh->vertices) {
        instance.boundsMin = glm::min(instance.boundsMin, vertex.position);
        instance.boundsMax = glm::max(instance.boundsMax, vertex.position);
    }
}
}

FRenderLightList PackRenderLights(const FRenderScene& scene)
{
    FRenderLightList list;
    for (const auto& point : scene.pointLights) {
        if (list.count == list.Capacity) break;
        list.positions[list.count] = point.worldPosition;
        list.sources[list.count++] = point.sourceIntensity;
    }
    list.points = list.count;
    for (const auto& sun : scene.directionalLights) {
        if (list.count == list.Capacity) break;
        if (sun.castShadows) {
            if (list.shadowSun < 0) list.shadowSun = list.count;
            ++list.requestedSunShadows;
        }
        list.positions[list.count] = -sun.direction;
        list.sources[list.count++] = sun.sourceIntensity;
    }
    return list;
}

FSunShadowFit FitSunShadow(const FRenderScene& scene, glm::vec3 direction, int resolution)
{
    const auto& camera = scene.camera;
    const float nearZ = camera.nearDistance > 0 ? camera.nearDistance : 0.1f;
    const auto axis = std::abs(direction.y) < 0.99f ? glm::vec3(0,1,0) : glm::vec3(0,0,1);
    const auto right = glm::normalize(glm::cross(direction, axis));
    const auto up = glm::cross(right, direction);
    const auto basis = glm::transpose(glm::mat3(right, up, direction));
    // Intersect the projected receiver bounds with the camera frustum's
    // footprint. Keep depth from *all* casters, including off-camera ones.
    glm::vec3 lo(1.e30f), hi(-1.e30f);
    float farZ = nearZ;
    bool missingBounds = false;
    for (const auto& mesh : scene.meshes) {
        if (!mesh.hasBounds) { missingBounds = true; continue; }
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 local(i&1 ? mesh.boundsMax.x : mesh.boundsMin.x,
                                  i&2 ? mesh.boundsMax.y : mesh.boundsMin.y,
                                  i&4 ? mesh.boundsMax.z : mesh.boundsMin.z);
            const glm::vec3 world(mesh.modelTransform * glm::vec4(local, 1));
            const auto p = basis * world;
            lo.z = std::min(lo.z, p.z);
            hi.z = std::max(hi.z, p.z);
            if (mesh.rasterVisible) {
                lo = glm::min(lo, p);
                hi = glm::max(hi, p);
                farZ = std::max(farZ, glm::dot(camera.eye - world, camera.backward));
            }
        }
    }
    farZ = missingBounds ? 1000.f : std::min(1000.f, std::ceil(farZ));
    glm::vec3 fmin(1.e30f), fmax(-1.e30f);
    for (int i = 0; i < 8; ++i) {
        const float z = i&4 ? farZ : nearZ;
        const auto offset = camera.right * (i&1 ? camera.rightPlane : camera.left) +
                            camera.up * (i&2 ? camera.top : camera.bottom);
        const auto corner = basis * (camera.eye - camera.backward * z + offset * (z / nearZ));
        fmin = glm::min(fmin, corner);
        fmax = glm::max(fmax, corner);
    }
    if (missingBounds || lo.x > hi.x) {
        lo = glm::min(lo, fmin);
        hi = glm::max(hi, fmax);
    } else {
        lo.x = std::max(lo.x, fmin.x); lo.y = std::max(lo.y, fmin.y);
        hi.x = std::min(hi.x, fmax.x); hi.y = std::min(hi.y, fmax.y);
    }
    // Quantize the extent independently of the center. Leave two texels
    // around the footprint for rounding, receiver offset and the PCF taps.
    const float extent = std::max(0.125f, std::ceil(std::max(hi.x-lo.x, hi.y-lo.y) * 8.f) / 8.f);
    FSunShadowFit fit;
    fit.texelSize = extent / float(std::max(resolution - 4, 1));
    const float scale = 2.f / (resolution * fit.texelSize);
    const auto center = glm::floor(glm::vec2(lo + hi) * (0.5f / fit.texelSize) + 0.5f) * fit.texelSize;
    fit.depthScale = 1.f / (hi.z - lo.z + 2.f);
    fit.worldToClip = glm::mat4(basis);
    for (int i = 0; i < 3; ++i)
        fit.worldToClip[i] *= glm::vec4(scale, scale, fit.depthScale, 1);
    fit.worldToClip[3] = glm::vec4(-center * scale, (1.f - lo.z) * fit.depthScale, 1);
    return fit;
}

glm::mat4 BuildViewProjection(const FRenderCamera& camera, const glm::mat4& clipSpaceCorrection)
{
    ACamera viewCamera;
    viewCamera.eye = camera.eye; viewCamera.u = camera.right; viewCamera.v = camera.up;
    viewCamera.w = camera.backward;
    const float nearDistance = camera.nearDistance > 0.0f ? camera.nearDistance : 0.1f;
    return clipSpaceCorrection * FTransform::MakeProjFCG(camera.left, camera.rightPlane,
        camera.bottom, camera.top, -nearDistance, -1000.0f) * FTransform::MakeView(viewCamera);
}

bool IsRenderMeshVisible(const FRenderCamera& camera, const FRenderMeshInstance& instance)
{
    if (!instance.hasBounds) return true;
    // CPU culling always uses the symmetric [-w, +w] clip volume, regardless of the active RHI.
    static const glm::mat4 correction = [] {
        glm::mat4 value(1.0f);
        value[0][0] = -1.0f; value[1][1] = -1.0f; value[3][3] = -1.0f;
        return value;
    }();
    const glm::mat4 clipMatrix = BuildViewProjection(camera, correction) * instance.modelTransform;
    glm::vec4 corners[8];
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 point((i & 1) ? instance.boundsMax.x : instance.boundsMin.x,
            (i & 2) ? instance.boundsMax.y : instance.boundsMin.y,
            (i & 4) ? instance.boundsMax.z : instance.boundsMin.z);
        corners[i] = clipMatrix * glm::vec4(point, 1.0f);
    }
    for (int plane = 0; plane < 6; ++plane) {
        bool outside = true;
        for (const auto& p : corners) {
            const float coordinate = plane < 2 ? p.x : plane < 4 ? p.y : p.z;
            const float distance = p.w + ((plane & 1) ? -coordinate : coordinate);
            if (!std::isfinite(distance) || distance >= -0.0001f) { outside = false; break; }
        }
        if (outside) return false;
    }
    return true;
}

FRenderMeshInstance MakeRenderMeshSnapshot(const UMeshComponent& component)
{
    FRenderMeshInstance instance;
    instance.mesh = component.mesh;
    if (!component.mesh) return instance;
    instance.sections = component.mesh->Sections().data();
    instance.sectionCount = static_cast<std::uint32_t>(component.mesh->Sections().size());
    UpdateBounds(instance);
    if (const Material* material = component.EffectiveOverride()) {
        instance.materialOverride = ResolveRenderMaterial(*material);
        instance.materialOverrideKind = component.sharedMaterial ? ERenderMaterialOverrideKind::SharedMaterial : ERenderMaterialOverrideKind::ComponentOverride;
    }
    if (component.mesh->materials.empty()) instance.materialSlots.push_back(ResolveRenderMaterial(component.mesh->material));
    else for (const Material& material : component.mesh->materials) instance.materialSlots.push_back(ResolveRenderMaterial(material));
    instance.triangleMaterialSlots = &component.mesh->triMaterial;
    instance.triangleMaterialSlotCount = component.mesh->triMaterial.size();
    instance.uvTiling = component.uvTiling;
    return instance;
}

namespace {
void AppendMesh(FRenderScene& result, FRenderMeshInstance instance, const glm::mat4& transform, const glm::mat3& normal,
                FMeshSceneProxy* proxy, std::uint32_t packedIndex, std::unordered_map<const Material*, std::uint32_t>& materialIdentities,
                std::uint32_t& nextMaterialIdentity, std::uint32_t& nextObjectIdentity, ERenderShadingModel shading) {
        auto identityFor = [&](const FResolvedRenderMaterial& material) {
            auto inserted = materialIdentities.emplace(material.source, nextMaterialIdentity);
            if (inserted.second) { result.materialsByIdentity.push_back(material); ++nextMaterialIdentity; }
            return inserted.first->second;
        };
        instance.modelTransform = transform;
        instance.normalTransform = normal;
        if (instance.mesh) {
            instance.sections = instance.mesh->Sections().data();
            instance.sectionCount = static_cast<std::uint32_t>(instance.mesh->Sections().size());
            instance.triangleMaterialSlots = &instance.mesh->triMaterial;
            instance.triangleMaterialSlotCount = instance.mesh->triMaterial.size();
        }
        if (instance.mesh && instance.boundsRevision != instance.mesh->GeometryRevision()) UpdateBounds(instance);
        if (proxy && instance.mesh) {
            if (!proxy->DrawCommandsInitialized || proxy->DrawCommandGeometryRevision != instance.mesh->GeometryRevision()) {
                proxy->DrawCommands = FMeshDrawCommandBuilder::Build(instance, packedIndex);
                proxy->DrawCommandGeometryRevision = instance.mesh->GeometryRevision();
                proxy->DrawCommandsInitialized = true;
                proxy->DrawCommandRebuildUnreported = true;
            }
            if (proxy->DrawCommandRebuildUnreported) { ++result.drawCommandRebuilds; proxy->DrawCommandRebuildUnreported = false; }
            instance.drawCommands = proxy->DrawCommands;
            for (auto& command : instance.drawCommands) command.instanceSlot = packedIndex;
        } else {
            instance.drawCommands = FMeshDrawCommandBuilder::Build(instance, packedIndex);
            ++result.drawCommandRebuilds;
        }
        if (instance.materialOverride) instance.materialOverrideIdentity = identityFor(*instance.materialOverride);
        instance.materialSlotIdentities.clear();
        for (const auto& slot : instance.materialSlots) instance.materialSlotIdentities.push_back(identityFor(slot));
        instance.shadingModel = shading;
        instance.objectIdentity = nextObjectIdentity++;
        instance.rasterVisible = IsRenderMeshVisible(result.camera, instance);
        if (instance.rasterVisible) result.visibleMeshIndices.push_back(result.meshes.size());
        else ++result.culledInstances;
        result.meshes.push_back(std::move(instance));
}
}

FRenderScene ExtractRenderSceneGameThread(const UWorld& world, const ACamera& camera, const FSceneViewOptions* viewOptions, int shadingModel)
{
    FRenderScene result;
    result.showGrid = viewOptions && viewOptions->showGrid;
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
    const ERenderShadingModel shading = ResolveShadingModel(shadingModel);
    result.shadingModel = shading;
    std::unordered_map<const Material*, std::uint32_t> materialIdentities;
    std::uint32_t nextMaterialIdentity = 1;
    std::uint32_t nextObjectIdentity = 1;
    bool environmentPropertiesResolved = false;
    bool actorSkyResolved = false;

    for (const AActor* actor : scene.Actors)
    {
        if (!actor) continue;
        const UMeshComponent* component = actor->mesh;
        if (!world.GetRenderScene() && component && component->mesh &&
            (!viewOptions || !viewOptions->hiddenActors.count(actor))) {
            const glm::mat4 transform = component->GetWorldMatrix();
            const glm::mat3 model3(transform);
            const float determinant = glm::determinant(model3);
            AppendMesh(result, MakeRenderMeshSnapshot(*component), transform,
                std::abs(determinant) > 0.000001f ? glm::transpose(glm::inverse(model3)) : glm::mat3(1.0f), nullptr, static_cast<std::uint32_t>(result.meshes.size()), materialIdentities, nextMaterialIdentity, nextObjectIdentity, shading);
        }

        if (viewOptions && viewOptions->hiddenActors.count(actor)) continue;
        const ALight* light = dynamic_cast<const ALight*>(actor);
        if (!light || !light->lightComp) continue;
        if (const auto* sun = dynamic_cast<const UDirectionalLightComponent*>(light->lightComp))
        {
            result.directionalLights.push_back({sun->Direction(), sun->LightColor * sun->LightIntensity, sun->castShadows});
        }
        else if (const auto* point = dynamic_cast<const PointLightComponent*>(light->lightComp))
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
    if (result.pointLights.empty() && result.directionalLights.empty())
    {
        result.usesDefaultPointLight = true;
        FRenderPointLight renderLight;
        renderLight.worldPosition = glm::vec3(6.0f, 8.0f, 2.0f);
        renderLight.sourceIntensity = glm::vec3(1.0f);
        result.pointLights.push_back(renderLight);
    }
    return result;
}

void AppendRenderSceneProxies(FRenderScene& result, FScene& scene, const std::unordered_set<std::uintptr_t>& hiddenActors)
{
    std::unordered_map<const Material*, std::uint32_t> identities;
    std::uint32_t nextMaterial = 1, nextObject = 1;
    for (const auto& material : result.materialsByIdentity) identities.emplace(material.source, nextMaterial++);
    nextObject += static_cast<std::uint32_t>(result.meshes.size());
    for (std::size_t i = 0; i < scene.Proxies.size(); ++i) {
        auto* proxy = static_cast<FMeshSceneProxy*>(scene.Proxies[i]);
        if (!hiddenActors.count(proxy->Owner))
            AppendMesh(result, proxy->Snapshot, scene.PrimitiveTransforms[i], scene.NormalTransforms[i], proxy,
                       static_cast<std::uint32_t>(i), identities, nextMaterial, nextObject, result.shadingModel);
    }
}
FRenderScene ExtractRenderScene(const UWorld& world, const ACamera& camera, const FSceneViewOptions* options, int shadingModel)
{
    auto result = ExtractRenderSceneGameThread(world, camera, options, shadingModel);
    if (auto* scene = world.GetRenderScene()) {
        std::unordered_set<std::uintptr_t> hidden;
        if (options) for (const auto* actor : options->hiddenActors) hidden.insert(reinterpret_cast<std::uintptr_t>(actor));
        AppendRenderSceneProxies(result, *scene, hidden);
    }
    return result;
}
