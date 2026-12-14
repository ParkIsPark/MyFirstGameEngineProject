#pragma once
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>
struct FWidgetDrawElement {
    glm::vec2 pos{}, size{}; glm::vec4 color{}, radii{}; float borderWidth = 0;
    enum Kind : uint8_t { Rect, Circle, Ring, Image, Glyph } kind = Rect;
    uint32_t texture = 0; glm::vec4 uv{}; float ringInner = 0, ringFill = 0; glm::vec4 clip{};
};
struct FWidgetDrawList { std::vector<FWidgetDrawElement> elements; glm::vec2 viewportSize{}; };
