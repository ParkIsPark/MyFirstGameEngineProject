#pragma once
#include "imgui.h"
#include <algorithm>
#include <limits>
namespace EditorWidgets {
bool IconButton(const char* lucideGlyph, const char* tooltip, bool active = false, bool enabled = true);
bool Segmented(const char* id, const char* const* labels, int count, int* current, const bool* enabled = nullptr);
inline void ApplyProportionalValues(float* values, int count, int axis, float previous, float next,
    float min = -std::numeric_limits<float>::infinity(), float max = std::numeric_limits<float>::infinity()) {
    values[axis] = previous;
    if (previous == 0.f) {
        // A zero edited axis has no scale ratio. Seed all axes uniformly.
        std::fill(values, values + count, std::clamp(next, min, max));
        return;
    }
    double lowestFactor = -std::numeric_limits<double>::infinity();
    double highestFactor = std::numeric_limits<double>::infinity();
    bool canScale = true;
    for (int i = 0; i < count; ++i) {
        const double value = values[i];
        if (value == 0) {
            if (min > 0 || max < 0) { canScale = false; break; }
            continue;
        }
        const double a = min / value, b = max / value;
        lowestFactor = std::max(lowestFactor, std::min(a, b));
        highestFactor = std::min(highestFactor, std::max(a, b));
    }
    if (!canScale || lowestFactor > highestFactor) {
        values[axis] = next;
        for (int i = 0; i < count; ++i) values[i] = std::clamp(values[i], min, max);
        return;
    }
    const double factor = std::clamp(double(next) / previous, lowestFactor, highestFactor);
    for (int i = 0; i < count; ++i) values[i] = static_cast<float>(values[i] * factor);
}
inline void ApplyProportionalScale(float* values, int axis, float previous, float next) { ApplyProportionalValues(values,3,axis,previous,next); }
bool DragFloatNLocked(const char* scope, const char* label, float* values, int count, float speed=.05f, float min=0.f, float max=0.f, bool color=false);
#define EDITOR_LOCKED_VALUES(label, values, count, ...) EditorWidgets::DragFloatNLocked(__FUNCTION__, label, values, count, __VA_ARGS__)
bool Vec3Activated();
bool Vec3Deactivated();
ImGuiID Vec3GestureId();
bool Vec3Active();
bool FilterChip(const char* label, ImU32 color, bool* on);
bool AssetTile(const char* id, const char* name, const char* type, const char* icon, ImU32 color, bool selected = false);
bool TreeRow(const char* label, const char* icon, bool selected, bool leaf);
void SectionHeader(const char* label, const char* rightText, bool* open);
}
