#pragma once

#include "USubsystem.h"

// R8 placeholder for the engine audio service.
class UAudioSubsystem final : public USubsystem
{
public:
    void Init() override;
    void Shutdown() override;
    void Update(float deltaSeconds);
};
