#include "Tickable.h"
#include "UWorldSubsystem.h"
#include <algorithm>
#include <memory>
#include <vector>

namespace {
struct FEntry { FTickableGameObject* Object; };
struct FRegistry {
    std::vector<std::shared_ptr<FEntry>> Entries;
    std::vector<std::shared_ptr<FEntry>> Pending;
    unsigned Depth = 0;
};
FRegistry& Registry() { static FRegistry Value; return Value; }
struct FTraversal {
    FRegistry& State;
    explicit FTraversal(FRegistry& InState) : State(InState) { ++State.Depth; }
    ~FTraversal() {
        if (--State.Depth == 0) {
            auto RemoveDead = [](auto& Entries) { Entries.erase(std::remove_if(Entries.begin(), Entries.end(), [](const auto& Entry) { return !Entry->Object; }), Entries.end()); };
            RemoveDead(State.Entries);
            RemoveDead(State.Pending);
            State.Entries.insert(State.Entries.end(), State.Pending.begin(), State.Pending.end());
            State.Pending.clear();
        }
    }
};
}
FTickableObjectBase::~FTickableObjectBase() = default;
FTickableGameObject::FTickableGameObject() { auto& State = Registry(); (State.Depth ? State.Pending : State.Entries).push_back(std::make_shared<FEntry>(FEntry{this})); }
FTickableGameObject::~FTickableGameObject() {
    auto& State = Registry();
    for (const auto& Entry : State.Entries) if (Entry->Object == this) Entry->Object = nullptr;
    for (const auto& Entry : State.Pending) if (Entry->Object == this) Entry->Object = nullptr;
    if (!State.Depth) State.Entries.erase(std::remove_if(State.Entries.begin(), State.Entries.end(), [](const auto& Entry) { return !Entry->Object; }), State.Entries.end());
}
void FTickableGameObject::TickObjects(UWorld* World, ELevelTick TickType, bool bIsPaused, float DeltaSeconds, const std::function<bool()>& AfterTick) {
    auto& State = Registry();
    FTraversal Traversal(State);
    const auto Snapshot = State.Entries;
    for (const auto& Entry : Snapshot) {
        auto* Object = Entry->Object;
        if (!Object || TickType == LEVELTICK_TimeOnly) continue;
        // Managed world subsystems are ticked and isolated by their collection,
        // even if a derived class overrides its tick type.
        if (auto* subsystem = dynamic_cast<UTickableWorldSubsystem*>(Object))
            if (subsystem->collectionManaged_) continue;
        if (TickType == LEVELTICK_ViewportsOnly && !Object->IsTickableInEditor()) continue;
        if (bIsPaused && !Object->IsTickableWhenPaused()) continue;
        auto* ObjectWorld = Object->GetTickableGameObjectWorld();
        if (ObjectWorld && ObjectWorld != World) continue;
        const auto Type = Object->GetTickableTickType();
        if (Type != ETickableTickType::Never && (Type == ETickableTickType::Always || Object->IsTickable())) {
            Object->Tick(DeltaSeconds);
            if (AfterTick && !AfterTick()) break;
        }
    }
}
