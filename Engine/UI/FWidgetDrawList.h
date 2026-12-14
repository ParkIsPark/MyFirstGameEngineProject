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
    void PushClip(glm::vec4 clip) {
        if (!clips_.empty()) { const auto& p=clips_.back(); clip=glm::vec4(glm::max(glm::vec2(clip),glm::vec2(p)),glm::min(glm::vec2(clip.z,clip.w),glm::vec2(p.z,p.w))); }
        clips_.push_back(clip);
    }
    void PopClip() { if(!clips_.empty()) clips_.pop_back(); }
    void ApplyClip(size_t begin) {
        if(clips_.empty()) return;
        const auto c=clips_.back();
        for(size_t i=begin;i<elements.size();++i) { auto& e=elements[i]; if(e.clipEnabled) e.clip=glm::vec4(glm::max(glm::vec2(e.clip),glm::vec2(c)),glm::min(glm::vec2(e.clip.z,e.clip.w),glm::vec2(c.z,c.w))); else { e.clip=c; e.clipEnabled=true; } }
    }
    // Pin immutable pixels, never a game-thread widget or a device object.
    std::unordered_map<uint32_t, std::shared_ptr<const FWidgetTextureData>> textures;
private: std::vector<glm::vec4> clips_;
};
