#include "UWorldSubsystem.h"
UWorldSubsystem::~UWorldSubsystem() = default;
void UWorldSubsystem::Initialize(UWorld& InWorld) { World = &InWorld; }
void UWorldSubsystem::Deinitialize() { World = nullptr; }
UWorld* UWorldSubsystem::GetWorld() const { return World; }
