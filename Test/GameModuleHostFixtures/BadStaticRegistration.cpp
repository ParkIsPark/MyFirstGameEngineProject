#include "../../Engine/Serialization/FArchive.h"
#include "../../Engine/World/AActor.h"
class ABadStaticActor : public AActor {};
REGISTER_ACTOR("BadStaticActor", ABadStaticActor)
