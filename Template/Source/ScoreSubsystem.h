#pragma once
#include "UWorldSubsystem.h"
#include "Reflection/FClassInfo.h"
class UScoreSubsystem : public UTickableWorldSubsystem {
public:
    void Tick(float dt) override;
    static FClassInfo* StaticClassInfo();
    float PointsPerSecond = 1.f;
    float Score = 0.f;
private:
    float LogCountdown = 0.f;
};
