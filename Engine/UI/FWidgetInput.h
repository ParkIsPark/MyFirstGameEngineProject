#pragma once
#include "../Input/FInputState.h"
#include <glm/glm.hpp>
#include <vector>
struct FPointerEvent { glm::vec2 pos{}; int button = -1; };
struct FKeyEvent { int key = 0; int mods = 0; };
struct FInputSnapshot {
    glm::vec2 cursor{}; bool down[3]{}, pressed[3]{}, released[3]{};
    glm::vec2 scroll{}; bool keyboardBlocked = false;
    std::vector<FKeyEvent> keyDowns, keyUps;
    std::vector<unsigned> chars; FInputState world;
};

// Release edges remain available to clear existing captures, without calling UI handlers.
inline void FilterWidgetInputSnapshot(FInputSnapshot& snapshot, bool keyboardAllowed, bool pointerAllowed) {
    if (!keyboardAllowed) { snapshot.keyboardBlocked = true; snapshot.keyDowns.clear(); snapshot.chars.clear(); }
    if (!pointerAllowed) { snapshot.cursor = {-1.0e9f, -1.0e9f}; for (bool& edge : snapshot.pressed) edge = false; }
}
