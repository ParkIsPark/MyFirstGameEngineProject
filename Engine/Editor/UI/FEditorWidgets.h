#pragma once
#include "imgui.h"
namespace EditorWidgets {
bool IconButton(const char* lucideGlyph, const char* tooltip, bool active = false, bool enabled = true);
bool Segmented(const char* id, const char* const* labels, int count, int* current, const bool* enabled = nullptr);
inline void ApplyProportionalValues(float* values, int count, int axis, float previous, float next) {
    if (previous == 0.f) { for (int i=0;i<count;++i) values[i]=next; return; }
    const float ratio=next/previous;
    for (int i=0;i<count;++i) if (i!=axis) values[i]*=ratio;
    values[axis]=next;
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
