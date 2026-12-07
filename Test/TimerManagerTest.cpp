#include "../Engine/World/FTimerManager.h"
#include "../Engine/World/Tickable.h"
#include <cassert>
#include <cmath>
struct FTestTickable : FTickableGameObject {
    int& Count; bool Paused;
    FTestTickable(int& InCount, bool InPaused = false) : Count(InCount), Paused(InPaused) {}
    void Tick(float) override { ++Count; }
    bool IsTickableWhenPaused() const override { return Paused; }
};
int main() {
    FTimerManager Manager;
    int Once = 0;
    auto One = Manager.SetTimer([&] { ++Once; }, 0.5f, false);
    Manager.Tick(0.25f); assert(Once == 0 && Manager.IsTimerActive(One));
    Manager.Tick(0.25f); Manager.Tick(0.25f); assert(Once == 1 && !Manager.IsTimerActive(One));
    int Loop = 0;
    auto Repeating = Manager.SetTimer([&] { ++Loop; }, 0.25f, true);
    for (int i = 0; i < 4; ++i) Manager.Tick(0.25f);
    assert(Loop == 4); Manager.ClearTimer(Repeating);
    int Catchup = 0;
    auto Fast = Manager.SetTimer([&] { ++Catchup; }, 0.03f, true);
    Manager.Tick(0.1f);
    assert(Catchup == 1 && std::abs(Manager.GetTimerRemaining(Fast) - 0.02f) < 0.00001f);
    Manager.ClearTimer(Fast);
    FTimerHandle Self;
    int Calls = 0;
    Self = Manager.SetTimer([&] { ++Calls; Manager.ClearTimer(Self); }, 0.25f, true);
    Manager.Tick(0.25f); Manager.Tick(0.25f); assert(Calls == 1 && !Self.IsValid());
    int Normal = 0, Paused = 0;
    FTickableGameObject::TickObjects(nullptr, LEVELTICK_All, false, 0.1f);
    { FTestTickable A(Normal), B(Paused, true);
      FTickableGameObject::TickObjects(nullptr, LEVELTICK_All, false, 0.1f);
      FTickableGameObject::TickObjects(nullptr, LEVELTICK_All, true, 0.1f);
      assert(Normal == 1 && Paused == 2); }
    FTickableGameObject::TickObjects(nullptr, LEVELTICK_All, false, 0.1f);
    assert(Normal == 1 && Paused == 2);
}
