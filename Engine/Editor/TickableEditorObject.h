#pragma once
#ifndef GAME_BUILD
#include "../World/Tickable.h"
class FTickableEditorObject : public FTickableObjectBase {
public:
    FTickableEditorObject();
    ~FTickableEditorObject() override;
    FTickableEditorObject(const FTickableEditorObject&) = delete;
    FTickableEditorObject& operator=(const FTickableEditorObject&) = delete;
    static void TickObjects(float DeltaSeconds);
};
#endif
