#include "ScoreSubsystem.h"
#include "Reflection/ReflectMacros.h"
#include <cstdio>
void UScoreSubsystem::Tick(float dt) {
    Score += PointsPerSecond * dt;
    LogCountdown -= dt;
    if (LogCountdown <= 0.f) {
        std::printf("[ScoreSubsystem] Score = %.2f rate = %.2f\n", Score, PointsPerSecond);
        LogCountdown = 1.f;
    }
}
REFLECT_BEGIN(UScoreSubsystem, UTickableWorldSubsystem, "ScoreSubsystem")
    PROP(PointsPerSecond, PF_Editable | PF_Saved)
REFLECT_END()
