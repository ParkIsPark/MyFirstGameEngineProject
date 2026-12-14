#pragma once
#include "../Input/FInputState.h"
#include <glm/glm.hpp>
#include <vector>
struct FPointerEvent { glm::vec2 pos{}; int button = -1; };
struct FKeyEvent { int key = 0; int mods = 0; };
struct FInputSnapshot {
    glm::vec2 cursor{}; bool down[3]{}, pressed[3]{}, released[3]{};
    glm::vec2 scroll{}; std::vector<FKeyEvent> keyDowns, keyUps;
    std::vector<unsigned> chars; FInputState world;
};
