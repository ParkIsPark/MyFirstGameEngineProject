#pragma once

#include "FRenderOutputs.h"
#include "FRenderQuality.h"
#include "FMeshDrawCommand.h"
#include "../Mesh/MaterialShading.h"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <unordered_set>

class ACamera;
struct Material;
class UMesh;
class UWorld;
struct FSceneViewOptions;
struct FMeshSection;

struct FRenderCamera
{
    glm::vec3 eye = glm::vec3(0.0f);
    glm::vec3 right = glm::vec3(1.0f, 0.0f, 0.0f);
    glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f);
    glm::vec3 backward = glm::vec3(0.0f, 0.0f, 1.0f);
    float left = -1.0f;
    float rightPlane = 1.0f;
    float bottom = -1.0f;
    float top = 1.0f;
    float nearDistance = 1.0f;
    float farDistance = 1000.0f;
    float fovDegrees = 60.0f;
    bool orthographic = false;
};

glm::mat4 BuildViewProjection(const FRenderCamera& camera, const glm::mat4& clipSpaceCorrection);

struct FResolvedRenderMaterial
{
    // Borrowed for this Render call only. Large CPU texture data remains owned
    // by the source material and is never copied into the per-frame snapshot.
    const Material* source = nullptr;
    glm::vec3 baseColor = glm::vec3(0.8f);
    float metallic = 0.0f;
    float specular = 0.5f;
    float roughness = 0.5f;
    float ao = 1.0f;
    float microOcclusion = 1.0f;
    glm::vec3 emissive = glm::vec3(0.0f);
    EMaterialBlendMode blendMode = EMaterialBlendMode::Opaque;
    float opacity = 1.0f;
    bool rayTracedGlass = false;
    float refraction = 1.52f;
    glm::vec3 transmittanceColor = glm::vec3(1.0f);
    float transmittanceDistance = 1.0f;
    bool castRayTracedShadows = true;
    bool twoSided = false;
    bool bTessellation = false;
    float displacementMagnitude = 4.0f, displacementCenter = 0.5f;
    std::uint64_t runtimeRevision = 0;
    std::string diffuseTexturePath;

    bool IsGlass() const { return blendMode == EMaterialBlendMode::Translucent && rayTracedGlass; }
    bool IsAlphaBlended() const {
        return IsAlphaBlendedMaterial(blendMode, rayTracedGlass, opacity);
    }
    FPhongMaterial Phong() const { return ToPhong(baseColor, metallic, roughness, ao, microOcclusion, specular); }
};

FResolvedRenderMaterial ResolveRenderMaterial(const Material& material);

enum class ERenderMaterialOverrideKind
{
    None,
    ComponentOverride,
    SharedMaterial,
};

struct FRenderMeshInstance
{
    std::shared_ptr<UMesh> meshOwner;
    const UMesh* mesh = nullptr;
    const FMeshSection* sections = nullptr;
    std::uint32_t sectionCount = 0;
    glm::vec3 boundsMin = glm::vec3(0.0f);
    glm::vec3 boundsMax = glm::vec3(0.0f);
    std::uint64_t boundsRevision = 0;
    bool hasBounds = false;
    bool rasterVisible = true;
    bool castShadow = true;
    float maxDrawDistance = 0.0f;
    glm::mat4 modelTransform = glm::mat4(1.0f);
    glm::mat3 normalTransform = glm::mat3(1.0f);
    // Component-wide shared/override material. Empty means the mesh's
    // triMaterial mapping must select from materialSlots.
    std::optional<FResolvedRenderMaterial> materialOverride;
    ERenderMaterialOverrideKind materialOverrideKind =
        ERenderMaterialOverrideKind::None;
    std::uint32_t materialOverrideIdentity = 0;
    // Scalar/path snapshots only. Each source is borrowed for texture bytes;
    // no Material object or texData vector is copied per frame.
    std::vector<FResolvedRenderMaterial> materialSlots;
    std::vector<std::uint32_t> materialSlotIdentities;
    // Borrowed mapping view for this render call. GeometryRevision is the
    // explicit invalidation contract; copying this potentially large vector
    // every frame would defeat snapshot extraction's bounded cost.
    const std::vector<std::uint32_t>* triangleMaterialSlots = nullptr;
    std::size_t triangleMaterialSlotCount = 0;
    glm::vec2 uvTiling = glm::vec2(1.0f);
    ERenderShadingModel shadingModel = ERenderShadingModel::Phong;
    std::uint32_t objectIdentity = 0;
    std::uintptr_t owner = 0; // opaque game-thread identity; never dereferenced on render thread
    std::vector<FMeshDrawCommand> drawCommands;
    std::uintptr_t componentIdentity = 0; // opaque, stable across extraction order changes
};

struct FRenderPointLight
{
    glm::vec3 worldPosition = glm::vec3(0.0f);
    // Unattenuated lightColor * lightIntensity. Consumers apply distance.
    glm::vec3 sourceIntensity = glm::vec3(1.0f);
    float attenuationRadius = 0.f;
};

struct FRenderDirectionalLight
{
    glm::vec3 direction = glm::vec3(0, 0, -1);
    glm::vec3 sourceIntensity = glm::vec3(1.0f);
    bool castShadows = true;
};

struct FRenderEnvironment
{
    std::string skyPath;
    glm::vec3 tint = glm::vec3(1.0f);
    glm::vec3 horizon = glm::vec3(0.10f, 0.12f, 0.16f);
    glm::vec3 zenith = glm::vec3(0.40f, 0.55f, 0.80f);
    float exponent = 1.0f;
};

struct FRenderScene
{
    FRenderCamera camera;
    FPostProcessSettings postProcessSettings;
    std::uint64_t worldHistoryId = 0;
    double viewTimeSeconds = 0.0;
    ERenderShadingModel shadingModel = ERenderShadingModel::Phong;
    std::vector<FRenderMeshInstance> meshes;
    // Raster-only visibility; meshes retains the complete ray input.
    std::vector<std::size_t> visibleMeshIndices;
    std::size_t culledInstances = 0;
    std::size_t culledDepthDraws = 0, culledBaseDraws = 0, culledTranslucencyDraws = 0;
    std::uint64_t drawCommandRebuilds = 0;
    // Dense scalar-only material table. Identity N is stored at index N-1.
    std::vector<FResolvedRenderMaterial> materialsByIdentity;
    std::vector<FRenderPointLight> pointLights;
    std::vector<FRenderDirectionalLight> directionalLights;
    bool usesDefaultPointLight = false;
    void EnsurePointLight();
    FRenderEnvironment environment;
    bool showGrid = false;
};

// Point slots stay first, followed by surface-to-sun directions. Both
// Vulkan lighting paths and the ray backend use the same ordering and cap.
struct FRenderLightList
{
    static constexpr int Capacity = 16;
    std::array<glm::vec3, Capacity> positions{}, sources{}, radii{};
    int points = 0, count = 0;
    int shadowSun = -1;
    int requestedSunShadows = 0;

    template<class Parameters>
    void SetRasterLights(Parameters& params, int pointLimit) const
    {
        params.uPointLightCount = points < pointLimit ? points : pointLimit;
        // Clamping the point loop never moves the packed sun slots.
        params.uDirectionalLightBase = points;
        params.uDirectionalLightCount = count - points;
        params.uPointLightRadii = radii;
        params.uPointLightPositions = positions;
        params.uPointLightSources = sources;
    }
};
FRenderLightList PackRenderLights(const FRenderScene& scene);

struct FSunShadowFit
{
    glm::mat4 worldToClip{1.0f}; // Native clip coordinates for the depth pass
    float texelSize = 0;
    float depthScale = 0;
};
FSunShadowFit FitSunShadow(const FRenderScene& scene, glm::vec3 direction, int resolution,
                           const glm::mat4& clipSpaceCorrection);

FRenderScene ExtractRenderScene(const UWorld& world, const ACamera& camera, const FSceneViewOptions* viewOptions = nullptr, int shadingModel = 2);
FRenderScene ExtractRenderSceneGameThread(const UWorld& world, const ACamera& camera, const FSceneViewOptions* viewOptions, int shadingModel);
class FScene;
void AppendRenderSceneProxies(FRenderScene& result, FScene& scene, const std::unordered_set<std::uintptr_t>& hiddenActors);

class UMeshComponent;
FRenderMeshInstance MakeRenderMeshSnapshot(const UMeshComponent& component);
float RenderMeshDisplacementReach(const FRenderMeshInstance& instance);
float RenderMaterialDisplacementReach(const Material& material);
void GetRenderMeshWorldBounds(const FRenderMeshInstance& instance, glm::vec3& minimum, glm::vec3& maximum);
void GetRenderMeshWorldBounds(const glm::vec3& localMin, const glm::vec3& localMax,
    const glm::mat4& transform, float reach, glm::vec3& minimum, glm::vec3& maximum);
bool IsRenderMeshVisible(const FRenderCamera& camera, const FRenderMeshInstance& instance);
bool IsRenderMeshComponentVisible(const FRenderCamera& camera, const UMeshComponent& component);
bool IsRenderMeshWithinDistance(const FRenderCamera& camera, const FRenderMeshInstance& instance);
bool IsRenderMeshInClipVolume(const FRenderMeshInstance& instance, const glm::mat4& worldToClip);
bool IsRenderMeshWithinRadius(const FRenderMeshInstance& instance, const glm::vec3& origin, float radius);
