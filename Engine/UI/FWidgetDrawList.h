#pragma once
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>
#include <memory>
#include <unordered_map>
struct FWidgetTextureData;
struct FWidgetDrawElement {
    glm::vec2 pos{}, size{}; glm::vec4 color{}, radii{}; float borderWidth = 0;
    enum Kind : uint8_t { Rect, Circle, Ring, Image, Glyph } kind = Rect;
    uint32_t texture = 0; glm::vec4 uv{}; float ringInner = 0, ringFill = 0; glm::vec4 clip{};
    bool clipEnabled = false; // [min, max) in widget coordinates, including empty intersections
};
struct FWidgetDrawList {
    std::vector<FWidgetDrawElement> elements;
    glm::vec2 viewportSize{};
    // Pin immutable pixels, never a game-thread widget or a device object.
    std::unordered_map<uint32_t, std::shared_ptr<const FWidgetTextureData>> textures;
};
