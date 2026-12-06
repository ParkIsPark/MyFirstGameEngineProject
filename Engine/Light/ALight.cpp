#include "ALight.h"
#include "FArchive.h"

REGISTER_ACTOR("Light", ALight)

// ALight is an actor that owns a LightComponent. The light component is a
// USceneComponent attached under the actor's root, so the light's world
// position follows the actor transform (GetWorldLocation()). On load the world
// serializer recreates the light as a child [Component] and wires lightComp.

ALight::ALight()
    : lightComp(nullptr)
{
}

ALight::ALight(LightComponent* comp)
    : lightComp(nullptr)
{
    SetLightComponent(comp);
}

void ALight::SetLightComponent(LightComponent* comp)
{
    CheckComponentMutationAllowed();
    if (comp == lightComp) return;
    if (comp && lightComp != RootComponent && comp != RootComponent && comp->attachParent != RootComponent)
        RootComponent->ReserveChildAttachment();
    AdoptComponent(comp);
    LightComponent* previous = lightComp;
    if (previous && previous == RootComponent) {
        USceneComponent* replacement = comp;
        if (!replacement) { replacement = new USceneComponent(); replacement->name = "DefaultSceneRoot"; }
        SetRootComponent(replacement);
    }
    if (previous) RemoveOwnedComponent(previous);
    lightComp = comp;
    if (comp && comp != RootComponent) comp->AttachTo(RootComponent);
}

void ALight::Serialize(FArchive& ar)
{
    AActor::Serialize(ar);   // name + root transform; the light is a child component
}
