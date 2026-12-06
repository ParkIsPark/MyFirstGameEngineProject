#pragma once
class ACamera;
struct FInputState;

class ASpectatorCamera
{
public:
    void Tick(ACamera& camera, const FInputState& input, float dt);
};
