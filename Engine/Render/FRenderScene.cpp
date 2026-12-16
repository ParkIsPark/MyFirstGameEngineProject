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
#include <chrono>
#include "FTransform.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace
{
constexpr float CameraFarDistance = 1000.f;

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
    result.specular = material.specular;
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
    result.rayTracedGlass = material.rayTracedGlass;
    result.refraction = optics.refraction;
    result.transmittanceColor = optics.transmittanceColor;
    result.transmittanceDistance = optics.transmittanceDistance;
    result.castRayTracedShadows = optics.castRayTracedShadows;
    result.twoSided = material.twoSided;
    result.bTessellation = material.bTessellation;
    result.displacementMagnitude = material.displacementMagnitude;
    result.displacementCenter = material.displacementCenter;
    result.runtimeRevision = material.RuntimeRevision();
    result.diffuseTexturePath = material.diffuseTexPath;
    return result;
}

namespace
{
// Displacement is applied after the model transform. Expand existing
// frustum tests and sun depth fitting in world units, even under scaling.
template<class T> float MaterialDisplacementReach(const T& material)
{
    return material.bTessellation ? std::abs(material.displacementMagnitude) *
        std::max(1.f, std::max(std::abs(material.displacementCenter), std::abs(1.f - material.displacementCenter))) : 0.f;
}

float DisplacementReach(const FRenderMeshInstance& instance)
{
    if (instance.materialOverride) return MaterialDisplacementReach(*instance.materialOverride);
    float radius = 0;
    for (const auto& material : instance.materialSlots) radius = std::max(radius, MaterialDisplacementReach(material));
    return radius;
}

void UpdateBounds(FRenderMeshInstance& instance)
{
    if (!instance.mesh) return;
    instance.boundsRevision = instance.mesh->GeometryRevision();
    instance.hasBounds = instance.mesh->LocalBounds(instance.boundsMin,instance.boundsMax);
}
}

float RenderMeshDisplacementReach(const FRenderMeshInstance& instance)
{
    return DisplacementReach(instance);
}

float RenderMaterialDisplacementReach(const Material& material)
{
    return MaterialDisplacementReach(material);
}

void FRenderScene::EnsurePointLight()
{
    if (pointLights.empty()) {
        pointLights.push_back({glm::vec3(6,8,2), glm::vec3(1.f)});
        usesDefaultPointLight = true;
    }
}

FRenderLightList PackRenderLights(const FRenderScene& scene)
{
    FRenderLightList list;
    for (const auto& point : scene.pointLights) {
        if (list.count == list.Capacity) break;
        list.radii[list.count].x = point.attenuationRadius;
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

FSunShadowFit FitSunShadow(const FRenderScene& scene, glm::vec3 direction, int resolution,
                           const glm::mat4& clipSpaceCorrection)
{
    const auto& camera = scene.camera;
    const float nearZ = camera.nearDistance > 0 ? camera.nearDistance : 0.1f;
    const auto axis = std::abs(direction.y) < 0.99f ? glm::vec3(0,1,0) : glm::vec3(0,0,1);
    const auto right = glm::normalize(glm::cross(direction, axis));
    const auto up = glm::cross(right, direction);
    const auto basis = glm::transpose(glm::mat3(right, up, direction));

    // Keep offscreen caster depth. Clip the receiver slice by radial distance
    // (independent of camera yaw), rounded up to a stable distance band.
    float minDepth = 1.e30f, maxDepth = -1.e30f;
    float radiusSquared = nearZ * nearZ;
    for (const auto& mesh : scene.meshes) {
        if (!mesh.hasBounds) continue;
        const float reach = DisplacementReach(mesh);
        for (int i = 0; i < 8; ++i) {
            const glm::vec3 local(i&1 ? mesh.boundsMax.x : mesh.boundsMin.x,
                                  i&2 ? mesh.boundsMax.y : mesh.boundsMin.y,
                                  i&4 ? mesh.boundsMax.z : mesh.boundsMin.z);
            const glm::vec3 world(mesh.modelTransform * glm::vec4(local, 1));
            const float depth = glm::dot(direction, world);
            minDepth = std::min(minDepth, depth - reach);
            maxDepth = std::max(maxDepth, depth + reach);
            if (mesh.rasterVisible) {
                const auto offset = world - camera.eye;
                float distanceSquared = glm::dot(offset, offset);
                if (reach > 0) {
                    const float distance = std::sqrt(distanceSquared) + reach;
                    distanceSquared = distance * distance;
                }
                radiusSquared = std::max(radiusSquared, distanceSquared);
            }
        }
    }
    if (minDepth > maxDepth) minDepth = maxDepth = 0.f;
    const float farZ = std::min(camera.orthographic ? camera.farDistance : CameraFarDistance, std::exp2(std::ceil(0.5f * std::log2(radiusSquared))));

    // Bound the entire truncated frustum with a camera-local sphere. Compute
    // its diameter before transforming the center so orientation cannot
    // affect rounding. The wider far corners determine the radius.
    const float centerZ = 0.5f * (nearZ + farZ);
    const float frustumScale = camera.orthographic ? 1.f : farZ / nearZ;
    const float x = std::max(std::abs(camera.left), std::abs(camera.rightPlane)) * frustumScale;
    const float y = std::max(std::abs(camera.bottom), std::abs(camera.top)) * frustumScale;
    const float halfDepth = farZ - centerZ;
    const float radius = std::sqrt(x*x + y*y + halfDepth*halfDepth);
    const float diameter = std::max(0.125f, std::ceil(16.f * radius) / 8.f);
    FSunShadowFit fit;
    fit.texelSize = diameter / float(std::max(resolution - 4, 1));
    const auto xy = glm::vec2(basis * (camera.eye - camera.backward * centerZ));
    const auto center = glm::floor(xy / fit.texelSize + 0.5f) * fit.texelSize;
    const float scale = 2.f / (resolution * fit.texelSize);
    fit.depthScale = 1.f / (maxDepth - minDepth + 2.f);

    // FCG homogeneous convention, w = -1. The RHI converts its near and
    // far endpoints (+1 and -1 after division) into native clip depth.
    glm::mat4 projection(1.f);
    projection[0][0] = projection[1][1] = -scale;
    projection[2][2] = 2.f * fit.depthScale;
    projection[3] = glm::vec4(center * scale, (1.f - minDepth) * projection[2][2] - 1.f, -1.f);
    fit.worldToClip = clipSpaceCorrection * projection * glm::mat4(basis);
    return fit;
}

glm::mat4 BuildViewProjection(const FRenderCamera& camera, const glm::mat4& clipSpaceCorrection)
{
    ACamera viewCamera;
    viewCamera.eye = camera.eye; viewCamera.u = camera.right; viewCamera.v = camera.up;
    viewCamera.w = camera.backward;
    const float nearDistance = camera.nearDistance > 0.0f ? camera.nearDistance : 0.1f;
    if (camera.orthographic) {
        glm::mat4 inverseGLCorrection(1.f);
        inverseGLCorrection[0][0]=-1.f; inverseGLCorrection[1][1]=-1.f; inverseGLCorrection[3][3]=-1.f;
        const auto projection=glm::ortho(camera.left,camera.rightPlane,camera.bottom,camera.top,nearDistance,std::max(camera.farDistance,nearDistance+1.f));
        return clipSpaceCorrection * inverseGLCorrection * projection * FTransform::MakeView(viewCamera);
    }
    return clipSpaceCorrection * FTransform::MakeProjFCG(camera.left, camera.rightPlane,
        camera.bottom, camera.top, -nearDistance, -CameraFarDistance) * FTransform::MakeView(viewCamera);
}

static bool IsRenderMeshVisible(const FRenderCamera& camera, const FRenderMeshInstance& instance, float reach)
{
    if (!instance.hasBounds) return true;
    // CPU culling always uses the symmetric [-w, +w] clip volume, regardless of the active RHI.
    static const glm::mat4 correction = [] {
        glm::mat4 value(1.0f);
        value[0][0] = -1.0f; value[1][1] = -1.0f; value[3][3] = -1.0f;
        return value;
    }();
    const auto projection = BuildViewProjection(camera, correction);
    const glm::mat4 clipMatrix = projection * instance.modelTransform;
    glm::vec4 corners[8];
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 point((i & 1) ? instance.boundsMax.x : instance.boundsMin.x,
            (i & 2) ? instance.boundsMax.y : instance.boundsMin.y,
            (i & 4) ? instance.boundsMax.z : instance.boundsMin.z);
        corners[i] = clipMatrix * glm::vec4(point, 1.0f);
    }
    for (int plane = 0; plane < 6; ++plane) {
        bool outside = true;
        float margin = 0.0001f;
        if (reach > 0) {
            glm::vec4 clipPlane(0,0,0,1);
            clipPlane[plane / 2] = (plane & 1) ? -1.f : 1.f;
            margin += reach * glm::length(glm::vec3(clipPlane * projection));
        }
        for (const auto& p : corners) {
            const float coordinate = plane < 2 ? p.x : plane < 4 ? p.y : p.z;
            const float distance = p.w + ((plane & 1) ? -coordinate : coordinate);
            if (!std::isfinite(distance) || distance >= -margin) { outside = false; break; }
        }
        if (outside) return false;
    }
    return true;
}

bool IsRenderMeshVisible(const FRenderCamera& camera, const FRenderMeshInstance& instance)
{
    return IsRenderMeshVisible(camera, instance, DisplacementReach(instance));
}

// Conservative world AABB contains the transformed local box and its displacement.
void GetRenderMeshWorldBounds(const FRenderMeshInstance& instance, glm::vec3& lo, glm::vec3& hi)
{
    GetRenderMeshWorldBounds(instance.boundsMin, instance.boundsMax, instance.modelTransform,
        DisplacementReach(instance), lo, hi);
}

void GetRenderMeshWorldBounds(const glm::vec3& localMin, const glm::vec3& localMax,
    const glm::mat4& transform, float reach, glm::vec3& lo, glm::vec3& hi)
{
    lo = glm::vec3(1.e30f); hi = glm::vec3(-1.e30f);
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 p(i & 1 ? localMax.x : localMin.x,
                          i & 2 ? localMax.y : localMin.y,
                          i & 4 ? localMax.z : localMin.z);
        const glm::vec3 world(transform * glm::vec4(p, 1.f));
        lo = glm::min(lo, world); hi = glm::max(hi, world);
    }
    lo -= glm::vec3(reach); hi += glm::vec3(reach);
}

static bool IsRenderMeshWithinDistance(const FRenderCamera& camera, const FRenderMeshInstance& instance, float reach)
{
    if (camera.orthographic || instance.maxDrawDistance <= 0.f || !instance.hasBounds) return true;
    glm::vec3 lo, hi;
    GetRenderMeshWorldBounds(instance.boundsMin, instance.boundsMax, instance.modelTransform, reach, lo, hi);
    const glm::vec3 nearest = glm::clamp(camera.eye, lo, hi);
    const glm::vec3 delta = camera.eye - nearest;
    const float distanceSquared = glm::dot(delta, delta);
    return !std::isfinite(distanceSquared) || distanceSquared <= instance.maxDrawDistance * instance.maxDrawDistance;
}

bool IsRenderMeshWithinDistance(const FRenderCamera& camera, const FRenderMeshInstance& instance)
{
    if (camera.orthographic || instance.maxDrawDistance <= 0.f || !instance.hasBounds) return true;
    return IsRenderMeshWithinDistance(camera, instance, DisplacementReach(instance));
}

bool IsRenderMeshComponentVisible(const FRenderCamera& camera, const UMeshComponent& component)
{
    if (!component.mesh || !component.IsVisible()) return false;
    FRenderMeshInstance bounds;
    bounds.hasBounds = component.mesh->LocalBounds(bounds.boundsMin, bounds.boundsMax);
    if (!bounds.hasBounds) return true;
    bounds.modelTransform = component.GetWorldMatrix();
    bounds.maxDrawDistance = component.MaxDrawDistance;
    float reach = 0.f;
    if (const Material* material = component.EffectiveOverride()) reach = MaterialDisplacementReach(*material);
    else if (component.mesh->materials.empty()) reach = std::max(reach, MaterialDisplacementReach(component.mesh->material));
    else for (const Material& material : component.mesh->materials) reach = std::max(reach, MaterialDisplacementReach(material));
    return IsRenderMeshWithinDistance(camera, bounds, reach) && IsRenderMeshVisible(camera, bounds, reach);
}

bool IsRenderMeshWithinRadius(const FRenderMeshInstance& instance, const glm::vec3& origin, float radius)
{
    if (radius <= 0.f || !instance.hasBounds) return true;
    glm::vec3 lo, hi; GetRenderMeshWorldBounds(instance, lo, hi);
    const glm::vec3 delta = origin - glm::clamp(origin, lo, hi);
    const float distanceSquared = glm::dot(delta, delta);
    return !std::isfinite(distanceSquared) || distanceSquared <= radius * radius;
}

bool IsRenderMeshInClipVolume(const FRenderMeshInstance& instance, const glm::mat4& worldToClip)
{
    if (!instance.hasBounds) return true;
    glm::vec3 lo, hi; GetRenderMeshWorldBounds(instance, lo, hi);
    glm::vec4 corners[8];
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 p(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z);
        corners[i] = worldToClip * glm::vec4(p, 1.f);
    }
    // [-w,w] also conservatively contains Vulkan's [0,w] depth interval.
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
    instance.componentIdentity = reinterpret_cast<std::uintptr_t>(&component);
    instance.mesh = component.mesh;
    instance.meshOwner = component.mesh.Owner();
    instance.maxDrawDistance = component.MaxDrawDistance;
    instance.castShadow = component.bCastShadow;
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
        instance.rasterVisible = IsRenderMeshWithinDistance(result.camera, instance) && IsRenderMeshVisible(result.camera, instance);
        if (instance.rasterVisible) result.visibleMeshIndices.push_back(result.meshes.size());
        else {
            ++result.culledInstances;
            for (const auto& command : instance.drawCommands) {
                if (command.pass == EMeshDrawPass::Depth) ++result.culledDepthDraws;
                else if (command.pass == EMeshDrawPass::Base) ++result.culledBaseDraws;
                else if (command.pass == EMeshDrawPass::Translucency) ++result.culledTranslucencyDraws;
            }
        }
        result.meshes.push_back(std::move(instance));
}
}

FRenderScene ExtractRenderSceneGameThread(const UWorld& world, const ACamera& camera, const FSceneViewOptions* viewOptions, int shadingModel)
{
    FRenderScene result;
    result.postProcessSettings = world.PostProcessSettings;
    result.worldHistoryId = world.RenderHistoryId;
    result.viewTimeSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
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
    result.camera.farDistance = camera.farDistance;
    result.camera.fovDegrees = camera.fov;
    result.camera.orthographic = camera.orthographic;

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
        if (!world.GetRenderScene() && component && component->IsVisible() && component->mesh &&
            (!viewOptions || !viewOptions->hiddenActors.count(actor))) {
            const glm::mat4 transform = component->GetWorldMatrix();
            const glm::mat3 model3(transform);
            const float determinant = glm::determinant(model3);
            auto snapshot = MakeRenderMeshSnapshot(*component);
            snapshot.owner = reinterpret_cast<std::uintptr_t>(actor);
            AppendMesh(result, std::move(snapshot), transform,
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
            renderLight.attenuationRadius = point->AttenuationRadius;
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

    if (result.directionalLights.empty()) result.EnsurePointLight();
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
        if (!hiddenActors.count(proxy->Owner)) {
            auto snapshot = proxy->Snapshot;
            snapshot.owner = proxy->Owner;
            AppendMesh(result, std::move(snapshot), scene.PrimitiveTransforms[i], scene.NormalTransforms[i], proxy,
                       static_cast<std::uint32_t>(i), identities, nextMaterial, nextObject, result.shadingModel);
        }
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
