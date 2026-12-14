#pragma once
#include "../Core/EngineAPI.h"

#include "USubsystem.h"

// R8 placeholder for the engine audio service.
class ENGINE_API UAudioSubsystem final : public USubsystem
{
public:
    void Init() override;
    void Shutdown() override;
    void Update(float deltaSeconds);
};
