#pragma once
#include "imgui.h"
namespace EditorWidgets {
bool IconButton(const char* lucideGlyph, const char* tooltip, bool active = false, bool enabled = true);
bool Segmented(const char* id, const char* const* labels, int count, int* current, const bool* enabled = nullptr);
bool Vec3Row(const char* label, float* xyz, float speed, float min = 0.f, float max = 0.f);
bool Vec3Activated();
bool FilterChip(const char* label, ImU32 color, bool* on);
bool AssetTile(const char* id, const char* name, const char* type, const char* icon, ImU32 color, bool selected = false);
bool TreeRow(const char* label, const char* icon, bool selected, bool leaf);
void SectionHeader(const char* label, const char* rightText, bool* open);
}
