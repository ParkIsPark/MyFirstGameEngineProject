#include "PointLightComponent.h"
#include "FArchive.h"
#include "../Core/Reflection/FClassInfo.h"

REGISTER_COMPONENT("PointLight", PointLightComponent)
namespace {
void LightChanged(void* value) { static_cast<PointLightComponent*>(value)->MarkRenderDynamicDataDirty(); }
FClassInfo pointInfo{ "PointLight", "", {
    {"LightIntensity", EPropType::Vec3, offsetof(PointLightComponent, LightIntensity), PF_Editable|PF_Saved|PF_CustomUI|PF_CustomSerialized, LightChanged},
    {"AttenuationRadius", EPropType::Float, offsetof(PointLightComponent, AttenuationRadius), PF_Editable|PF_Saved|PF_CustomUI|PF_CustomSerialized, LightChanged},
}, EClassKind::Component, nullptr, [](UActorComponent* p)->void* { return dynamic_cast<PointLightComponent*>(p); }, &typeid(PointLightComponent)};
struct RegisterPointInfo { RegisterPointInfo() { RegisterClassInfo(&pointInfo, nullptr); } } registerPointInfo;
}

PointLightComponent::PointLightComponent()
    : LightComponent(glm::vec3(1.0f), glm::vec3(1.0f))
{
}

PointLightComponent::PointLightComponent(glm::vec3 color, glm::vec3 intensity)
    : LightComponent(color, intensity)
{
}

void PointLightComponent::Serialize(FArchive& ar)
{
    LightComponent::Serialize(ar);   // transform + color/intensity (position is the transform)
    ar.Field("AttenuationRadius", AttenuationRadius);
}
