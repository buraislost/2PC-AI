#pragma once

// Widget kit for the settings UI: uppercase eyebrows, rounded cards made of
// 37 px rows (label left, compact control right), animated pill toggles,
// dropdowns with a soft popup, short sliders with an editable value box,
// navigation items and small helpers.

#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include "theme.h"

namespace ui {

enum class Kind { Default, Primary, Danger };

// ---------------------------------------------------------------- basics
void Text(const char* text, ImU32 color = theme::TEXT, ImFont* font = nullptr);
void EmptyHint(const char* text);
void Eyebrow(const char* text);  // small uppercase faint label

// ---------------------------------------------------------------- layout
// Two equal columns (one when narrow). Call NextColumn() before each column's cards.
void BeginColumns(const char* id, int columns = 0);
void NextColumn();
void EndColumns();

// Card with an eyebrow title above it. Put Row* calls between Begin/End.
void BeginCard(const char* title);
void EndCard();

// ---------------------------------------------------------------- controls
bool IconButton(const char* glyph, const char* tip, bool enabled = true, ImU32 tint = 0);
bool Button(Kind kind, const char* label, float width = 0.0f, bool enabled = true);
bool Toggle(const char* id, bool* value);  // animated 30x18 pill
bool NavItem(const char* id, const char* icon, const char* label, bool selected, ImU32 dot = 0, const char* badge = nullptr);

// ---------------------------------------------------------------- rows (inside a card)
// Attach a tooltip (info icon after the label) to the next row.
void Tip(const char* text);
bool RowToggle(const char* label, bool* value);
bool RowSelect(const char* label, int* index, const char* const* items, int count);
bool RowKey(const char* label, std::string* key);  // KeyWatcher names or "" (none)
bool RowSliderInt(const char* label, int* value, int min, int max, const char* format = "%d");
bool RowSliderFloat(const char* label, float* value, float min, float max, const char* format = "%.1f");
bool RowPercent(const char* label, double* value);  // 0..1 shown as %
bool RowRange(const char* label, float* lo, float* hi, float min, float max, const char* format = "%.2f");
bool RowIntPair(const char* label, const char* tagA, int* a, const char* tagB, int* b, int min, int max);
bool RowInt(const char* label, int* value, int min, int max, const char* format = "%d");
bool RowDouble(const char* label, double* value, double min, double max, const char* format = "%.3f", float speed = 0.005f);
bool RowText(const char* label, std::string* value, const char* hint = nullptr, float width = 190.0f);
bool RowButton(const char* label, const char* text, bool enabled = true);
void RowValue(const char* label, const char* value, ImU32 color = theme::TEXT_MUTED, ImU32 dot = 0);
// Free-form row: returns the top-left of the control area (`width` x `height`, right-aligned);
// draw there, then call RowEnd().
ImVec2 RowBegin(const char* label, float width, float height, float rowHeight = theme::ROW_H);
void RowEnd();

// Segmented control (2-4 short options) in a row.
bool RowSegmented(const char* label, int* index, const char* const* items, int count, float width = 196.0f);
// Click, then press a mouse button to bind it (Left / Right / Mouse 4 / Mouse 5).
// Backspace clears, Esc cancels. Values are KeyWatcher names or "" (none).
bool RowKeyBind(const char* label, std::string* key);
// Informational line inside a card: icon, text, optional faint detail on the right.
void RowNotice(const char* icon, ImU32 iconColor, const char* text, const char* detail = nullptr);

// ---------------------------------------------------------------- visual items (inside a card)
// Capture square with the FOV circle and (optional) dynamic FOV ring.
void FovPreview(int captureSize, int fov, int dynamicFov, bool dynamicOn);
// 2D pad: drag the dot to set an X/Y offset in [-range, range].
bool OffsetPad(const char* label, int* x, int* y, int range);
// Bar chart editor: drag bars to set values, add/remove steps. `stepMs` is used for the summary.
bool PatternEditor(const char* id, std::vector<int32_t>* pattern, int stepMs);
// Grid of selectable tiles (title + one-line description).
struct Tile {
    const char* title;
    const char* description;
};
bool Tiles(const char* id, int* index, const Tile* tiles, int count, int columns = 2);

template <typename E>
bool RowEnumSegmented(const char* label, E* value, std::initializer_list<std::pair<E, const char*>> options,
                      float width = 196.0f) {
    const char* items[8];
    int count = 0;
    int index = -1;
    for (const auto& [v, name] : options) {
        if (count >= 8) break;
        if (v == *value) index = count;
        items[count++] = name;
    }
    if (!RowSegmented(label, &index, items, count, width) || index < 0) return false;
    *value = (options.begin() + index)->first;
    return true;
}

template <typename E>
bool RowEnum(const char* label, E* value, std::initializer_list<std::pair<E, const char*>> options) {
    const char* items[16];
    int count = 0;
    int index = -1;
    for (const auto& [v, name] : options) {
        if (count >= 16) break;
        if (v == *value) index = count;
        items[count++] = name;
    }
    if (!RowSelect(label, &index, items, count) || index < 0) return false;
    *value = (options.begin() + index)->first;
    return true;
}

} // namespace ui
