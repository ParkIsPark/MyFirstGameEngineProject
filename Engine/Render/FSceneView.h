#pragma once
#include <unordered_set>
class AActor;
struct FSceneViewOptions
{
    std::unordered_set<const AActor*> hiddenActors;
    bool showGrid = false;
};
