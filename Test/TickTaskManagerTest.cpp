// Build/run from repository root in a VS2022 x86 developer prompt:
// cl /nologo /utf-8 /std:c++17 /EHsc Test\TickTaskManagerTest.cpp Engine\World\FTickTaskManager.cpp /Fo:%TEMP%\ /Fe:%TEMP%\TickTaskManagerTest.exe
// %TEMP%\TickTaskManagerTest.exe
#include "../Engine/World/FTickTaskManager.h"
#include <cassert>
#include <cmath>
#include <functional>
#include <iostream>
#include <vector>

struct FTestTick : FTickFunction {
    std::function<void(float)> Action;
    FTestTick() { bCanEverTick = true; }
    void ExecuteTick(float delta, ELevelTick) override { Action(delta); }
};

int main()
{
    FTickTaskManager manager;
    FTestTick pre, start, post;
    std::vector<int> order;
    pre.Action = [&](float) { order.push_back(1); };
    start.TickGroup = TG_StartPhysics; start.Action = [&](float) { order.push_back(2); };
    post.TickGroup = TG_PostPhysics; post.Action = [&](float) { order.push_back(3); };
    manager.AddTickFunction(&post); manager.AddTickFunction(&start); manager.AddTickFunction(&pre);
    manager.StartFrame(.1f, LEVELTICK_All, false);
    manager.RunTickGroup(TG_PrePhysics); manager.RunTickGroup(TG_StartPhysics); manager.RunTickGroup(TG_PostPhysics); manager.EndFrame();
    assert((order == std::vector<int>{1, 2, 3}));
    manager.RemoveTickFunction(&pre); manager.RemoveTickFunction(&start); manager.RemoveTickFunction(&post);

    FTestTick interval; std::vector<float> deltas;
    interval.TickInterval = .5f; interval.Action = [&](float delta) { deltas.push_back(delta); };
    manager.AddTickFunction(&interval);
    for (int i = 0; i < 10; ++i) { manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.EndFrame(); }
    assert(deltas.size() == 2 && std::abs(deltas[0] - .5f) < 1.e-5f && std::abs(deltas[1] - .5f) < 1.e-5f);
    manager.RemoveTickFunction(&interval);

    FTestTick normal, paused; int normalCount = 0, pausedCount = 0;
    normal.Action = [&](float) { ++normalCount; }; paused.Action = [&](float) { ++pausedCount; }; paused.bTickEvenWhenPaused = true;
    manager.AddTickFunction(&normal); manager.AddTickFunction(&paused);
    manager.StartFrame(.1f, LEVELTICK_PauseTick, true); manager.RunTickGroup(TG_PrePhysics); manager.EndFrame();
    assert(normalCount == 0 && pausedCount == 1);
    manager.RemoveTickFunction(&normal); manager.RemoveTickFunction(&paused);

    FTestTick adder, added; int addedCount = 0;
    adder.Action = [&](float) { manager.AddTickFunction(&added); }; added.Action = [&](float) { ++addedCount; };
    added.TickGroup = TG_PostPhysics; manager.AddTickFunction(&adder);
    manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.RunTickGroup(TG_PostPhysics); manager.EndFrame();
    assert(addedCount == 0);
    manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.RunTickGroup(TG_PostPhysics); manager.EndFrame();
    assert(addedCount == 1);
    manager.RemoveTickFunction(&adder); manager.RemoveTickFunction(&added);

    FTestTick remover, removed; int removedCount = 0;
    remover.Action = [&](float) { manager.RemoveTickFunction(&removed); }; removed.Action = [&](float) { ++removedCount; };
    removed.TickGroup = TG_PostPhysics; manager.AddTickFunction(&remover); manager.AddTickFunction(&removed);
    manager.StartFrame(.1f, LEVELTICK_All, false); manager.RunTickGroup(TG_PrePhysics); manager.RunTickGroup(TG_PostPhysics); manager.EndFrame();
    assert(removedCount == 0);
    std::cout << "tick task manager: PASS\n";
}
