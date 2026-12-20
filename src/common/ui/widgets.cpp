#include "widgets.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include <imgui_internal.h>
#include <imgui_stdlib.h>

using namespace theme;

namespace ui {
namespace {

const char* g_pendingTip = nullptr;
int g_cardRow = 0;          // rows drawn in the current card (for dividers)
ImVec2 g_rowOrigin;         // current row's top-left
float g_rowWidth = 0.0f;
float g_rowHeight = ROW_H;

// Colors drawn by hand honour BeginDisabled() (style alpha).
ImU32 C(ImU32 color) {
    return ImGui::GetColorU32(color);
}

ImFont* Font(ImFont* f) {
    return f ? f : ImGui::GetFont();
}

void TextAt(ImFont* font, ImVec2 pos, ImU32 color, const char* text) {
    font = Font(font);
    ImGui::GetWindowDrawList()->AddText(font, font->FontSize, pos, C(color), text);
}

ImVec2 TextSize(ImFont* font, const char* text) {
    font = Font(font);
    return font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, text);
}

std::string Upper(const char* text) {
    std::string s(text);
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
    return s;
}

// Smoothly approach `target`; state kept per item id in the window storage.
float Animate(ImGuiID id, float target, float speed = 14.0f) {
    ImGuiStorage* st = ImGui::GetStateStorage();
    float v = st->GetFloat(id, target);
    const float dt = ImGui::GetIO().DeltaTime;
    v += (target - v) * std::min(1.0f, dt * speed);
    if (std::fabs(target - v) < 0.001f) v = target;
    st->SetFloat(id, v);
    return v;
}

ImU32 Mix(ImU32 a, ImU32 b, float t) {
    const ImVec4 x = ImGui::ColorConvertU32ToFloat4(a);
    const ImVec4 y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32(ImLerp(x, y, t));
}

// Filled value box (drag to change, double-click to type), caption font.
template <typename T>
bool ValueBox(const char* id, ImGuiDataType type, T* value, T min, T max, const char* format, float speed, float width) {
    ImGui::PushFont(GetFonts().caption);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6, (FIELD_H - GetFonts().caption->FontSize) * 0.5f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Vec(CONTROL));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, Vec(HOVER));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, Vec(SELECTED));
    ImGui::SetNextItemWidth(width);
    const bool changed = ImGui::DragScalar(id, type, value, speed, &min, &max, format, ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();
    ImGui::PopFont();
    return changed;
}

void Tag(const char* tag) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 ts = TextSize(GetFonts().caption, tag);
    ImGui::Dummy(ImVec2(ts.x + 6, FIELD_H));
    TextAt(GetFonts().caption, ImVec2(p.x, p.y + (FIELD_H - ts.y) * 0.5f), TEXT_FAINT, tag);
}

float TagWidth(const char* tag) {
    return TextSize(GetFonts().caption, tag).x + 6;
}

} // namespace

// ============================================================================
// basics
// ============================================================================

void Text(const char* text, ImU32 color, ImFont* font) {
    if (font) ImGui::PushFont(font);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    if (font) ImGui::PopFont();
}

void EmptyHint(const char* text) {
    ImGui::Dummy(ImVec2(0, 14));
    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 size = TextSize(GetFonts().caption, text);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (w - size.x) * 0.5f));
    Text(text, TEXT_FAINT, GetFonts().caption);
    ImGui::Dummy(ImVec2(0, 8));
}

void Eyebrow(const char* text) {
    const std::string upper = Upper(text);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImFont* f = GetFonts().header;
    TextAt(f, ImVec2(p.x + 3, p.y), TEXT_FAINT, upper.c_str());
    ImGui::Dummy(ImVec2(1, f->FontSize + 7));
}

// ============================================================================
// layout
// ============================================================================

// BeginTable returns false when the table is clipped or has no room; then
// TableNextColumn / EndTable must not be called. Track that per nesting level.
namespace {
ImVector<bool> g_columnsOpen;
}

void BeginColumns(const char* id, int columns) {
    if (columns <= 0) columns = ImGui::GetContentRegionAvail().x >= 560.0f ? 2 : 1;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(6, 0));
    g_columnsOpen.push_back(
        ImGui::BeginTable(id, columns, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX));
}

void NextColumn() {
    if (!g_columnsOpen.empty() && g_columnsOpen.back()) ImGui::TableNextColumn();
}

void EndColumns() {
    if (!g_columnsOpen.empty()) {
        if (g_columnsOpen.back()) ImGui::EndTable();
        g_columnsOpen.pop_back();
    }
    ImGui::PopStyleVar();
}

void BeginCard(const char* title) {
    if (title && *title) Eyebrow(title);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Vec(CARD));
    ImGui::PushStyleColor(ImGuiCol_Border, Vec(BORDER));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, CARD_RADIUS);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 0));
    ImGui::BeginChild(title, ImVec2(-FLT_MIN, 0),
                      ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 0));
    g_cardRow = 0;
}

void EndCard() {
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::Dummy(ImVec2(0, 16));
}

// ============================================================================
// controls
// ============================================================================

bool IconButton(const char* glyph, const char* tip, bool enabled, ImU32 tint) {
    ImGui::PushID(glyph);
    ImGui::PushID(tip);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 size(30, 30);
    bool clicked = ImGui::InvisibleButton("##icon", size);
    const bool hovered = enabled && ImGui::IsItemHovered();
    if (!enabled) clicked = false;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hovered) dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), C(HOVER), NAV_RADIUS);
    const ImU32 color = !enabled ? TEXT_FAINT : (tint ? tint : (hovered ? TEXT_STRONG : TEXT_MUTED));
    const ImVec2 ts = TextSize(nullptr, glyph);
    TextAt(nullptr, ImVec2(p.x + (size.x - ts.x) * 0.5f, p.y + (size.y - ts.y) * 0.5f - 1), color, glyph);
    if (hovered && tip && *tip) ImGui::SetTooltip("%s", tip);
    ImGui::PopID();
    ImGui::PopID();
    ImGui::SameLine(0, 0);
    return clicked;
}

bool Button(Kind kind, const char* label, float width, bool enabled) {
    ImFont* f = GetFonts().caption;
    const ImVec2 ts = TextSize(f, label);
    const float h = 30.0f;
    const float w = width > 0 ? width : ts.x + 28.0f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(label, ImVec2(w, h));
    const bool hovered = enabled && ImGui::IsItemHovered();
    if (!enabled) clicked = false;

    ImU32 fill = hovered ? RAISED_HOVER : CONTROL, text = TEXT;
    if (kind == Kind::Primary) {
        fill = hovered ? ACCENT_HOVER : ACCENT;
        text = WHITE;
    } else if (kind == Kind::Danger) {
        fill = hovered ? DANGER_HOVER : DANGER;
        text = WHITE;
    }
    if (!enabled) {
        fill = CONTROL;
        text = TEXT_FAINT;
    }
    ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + w, p.y + h), C(fill), RADIUS + 1);
    TextAt(f, ImVec2(p.x + (w - ts.x) * 0.5f, p.y + (h - ts.y) * 0.5f), text, label);
    return clicked;
}

bool Toggle(const char* id, bool* value) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 size(33, 20);
    const bool clicked = ImGui::InvisibleButton(id, size);
    if (clicked) *value = !*value;
    const bool hovered = ImGui::IsItemHovered();
    const float t = Animate(ImGui::GetItemID(), *value ? 1.0f : 0.0f);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = size.y * 0.5f;
    ImU32 track = Mix(TOGGLE_OFF, ACCENT, t);
    if (hovered) track = Mix(track, WHITE, 0.08f);
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), C(track), r);
    const float kx = ImLerp(p.x + r, p.x + size.x - r, t);
    dl->AddCircleFilled(ImVec2(kx, p.y + r), r - 2.5f, C(Mix(KNOB_OFF, WHITE, t)), 20);
    return clicked;
}

bool NavItem(const char* id, const char* icon, const char* label, bool selected, ImU32 dot, const char* badge) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = 34.0f;
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    const float t = Animate(ImGui::GetItemID(), selected ? 1.0f : (hovered ? 0.45f : 0.0f), 18.0f);
    const ImU32 idle = Mix(TEXT_MUTED, TEXT, 0.45f);
    ImFont* lf = GetFonts().semibold;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (t > 0.01f) {
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), C(Mix(SIDEBAR, SELECTED, std::min(1.0f, t))), NAV_RADIUS);
    }
    const float cy = p.y + h * 0.5f;
    float x = p.x + 12;
    if (icon) {
        const ImVec2 is = TextSize(nullptr, icon);
        TextAt(nullptr, ImVec2(x + 8 - is.x * 0.5f, cy - is.y * 0.5f - 1), selected ? ACCENT : (hovered ? TEXT : idle), icon);
        x += 29;
    }
    const ImVec2 ls = TextSize(lf, label);
    TextAt(lf, ImVec2(x, cy - ls.y * 0.5f - 1), selected ? TEXT_STRONG : (hovered ? TEXT : idle), label);

    float right = p.x + w - 12;
    if (dot) {
        dl->AddCircleFilled(ImVec2(right - 3, cy), 3.5f, C(dot), 12);
        right -= 14;
    }
    if (badge && *badge) {
        ImFont* f = GetFonts().caption;
        const ImVec2 bs = TextSize(f, badge);
        TextAt(f, ImVec2(right - bs.x, cy - bs.y * 0.5f), selected ? ACCENT : TEXT_FAINT, badge);
    }
    return clicked;
}

// ============================================================================
// rows
// ============================================================================

void Tip(const char* text) {
    g_pendingTip = text;
}

ImVec2 RowBegin(const char* label, float width, float height, float rowHeight) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (g_cardRow++ > 0) {
        dl->AddLine(ImVec2(p.x, p.y + 0.5f), ImVec2(p.x + w, p.y + 0.5f), C(BORDER));
    }
    g_rowOrigin = p;
    g_rowWidth = w;
    g_rowHeight = rowHeight;

    const char* tip = g_pendingTip;
    g_pendingTip = nullptr;
    if (label && *label && label[0] != '#') {
        ImFont* f = GetFonts().semibold;
        const ImVec2 ls = TextSize(f, label);
        const float ly = p.y + (std::min(rowHeight, ROW_H) - ls.y) * 0.5f - 1;
        TextAt(f, ImVec2(p.x, ly), TEXT, label);
        if (tip) {
            ImFont* cf = GetFonts().caption;
            const ImVec2 is = TextSize(cf, icon::INFO);
            const ImVec2 ip(p.x + ls.x + 7, p.y + (std::min(rowHeight, ROW_H) - is.y) * 0.5f);
            const bool hovered = ImGui::IsMouseHoveringRect(ip, ImVec2(ip.x + is.x, ip.y + is.y));
            TextAt(cf, ip, hovered ? TEXT : TEXT_FAINT, icon::INFO);
            if (hovered) {
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(300);
                ImGui::TextUnformatted(tip);
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
        }
    }
    // Normal controls centre on the label line; tall ones (charts) centre in their own row.
    const float cy = height >= ROW_H ? (rowHeight - height) * 0.5f : (std::min(rowHeight, ROW_H) - height) * 0.5f;
    const ImVec2 c(p.x + w - width, p.y + cy);
    ImGui::SetCursorScreenPos(c);
    return c;
}

void RowEnd() {
    ImGui::SetCursorScreenPos(g_rowOrigin);
    ImGui::Dummy(ImVec2(g_rowWidth, g_rowHeight));
}

bool RowToggle(const char* label, bool* value) {
    RowBegin(label, 33, 20);
    const bool changed = Toggle((std::string("##") + label).c_str(), value);
    RowEnd();
    return changed;
}

bool RowSelect(const char* label, int* index, const char* const* items, int count) {
    const float cw = 150.0f;
    const ImVec2 a = RowBegin(label, cw, FIELD_H);
    bool changed = false;
    ImGui::PushID(label);

    const bool clicked = ImGui::InvisibleButton("##select", ImVec2(cw, FIELD_H));
    const bool hovered = ImGui::IsItemHovered();
    const bool open = ImGui::IsPopupOpen("##options");
    if (clicked) ImGui::OpenPopup("##options");

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, ImVec2(a.x + cw, a.y + FIELD_H), C(hovered || open ? RAISED_HOVER : CONTROL), RADIUS);
    ImFont* f = GetFonts().caption;
    const char* text = (*index >= 0 && *index < count) ? items[*index] : "Select";
    const ImVec2 ts = TextSize(f, text);
    dl->PushClipRect(a, ImVec2(a.x + cw - 26, a.y + FIELD_H), true);
    TextAt(f, ImVec2(a.x + 10, a.y + (FIELD_H - ts.y) * 0.5f), hovered || open ? TEXT : TEXT_MUTED, text);
    dl->PopClipRect();
    const ImVec2 cs = TextSize(f, icon::CHEVRON_DOWN);
    TextAt(f, ImVec2(a.x + cw - 10 - cs.x, a.y + (FIELD_H - cs.y) * 0.5f), TEXT_MUTED, icon::CHEVRON_DOWN);

    // Popup: soft rounded panel centred vertically over the row (right edges
    // aligned with the field), check mark on the selected option.
    float popupW = cw;
    for (int i = 0; i < count; ++i) popupW = std::max(popupW, TextSize(f, items[i]).x + 48);
    const float popupH = 12.0f + count * 30.0f - 2.0f;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    float popupY = a.y + FIELD_H * 0.5f - popupH * 0.5f;
    popupY = std::clamp(popupY, vp->Pos.y + 8.0f, std::max(vp->Pos.y + 8.0f, vp->Pos.y + vp->Size.y - popupH - 8.0f));
    ImGui::SetNextWindowPos(ImVec2(a.x + cw - popupW, popupY));
    ImGui::SetNextWindowSize(ImVec2(popupW, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6, 6));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 2));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, Vec(POPUP));
    ImGui::PushStyleColor(ImGuiCol_Border, Vec(BORDER_STRONG));
    if (ImGui::BeginPopup("##options", ImGuiWindowFlags_NoMove)) {
        for (int i = 0; i < count; ++i) {
            ImGui::PushID(i);
            const ImVec2 r = ImGui::GetCursorScreenPos();
            const float rw = ImGui::GetContentRegionAvail().x;
            const float rh = 28.0f;
            const bool pick = ImGui::InvisibleButton("##opt", ImVec2(rw, rh));
            const bool hov = ImGui::IsItemHovered();
            ImDrawList* pdl = ImGui::GetWindowDrawList();
            if (hov) pdl->AddRectFilled(r, ImVec2(r.x + rw, r.y + rh), ImGui::GetColorU32(HOVER), NAV_RADIUS);
            const bool sel = i == *index;
            if (sel) {
                const ImVec2 ks = TextSize(f, icon::CHECK);
                pdl->AddText(f, f->FontSize, ImVec2(r.x + 10, r.y + (rh - ks.y) * 0.5f), ImGui::GetColorU32(ACCENT), icon::CHECK);
            }
            const ImVec2 its = TextSize(f, items[i]);
            pdl->AddText(f, f->FontSize, ImVec2(r.x + 32, r.y + (rh - its.y) * 0.5f),
                         ImGui::GetColorU32(hov ? ACCENT_HOVER : (sel ? TEXT_STRONG : TEXT)), items[i]);
            if (pick) {
                if (*index != i) {
                    *index = i;
                    changed = true;
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);

    ImGui::PopID();
    RowEnd();
    return changed;
}

bool RowKey(const char* label, std::string* key) {
    static const char* const kNames[] = {"None", "Left mouse", "Right mouse", "Mouse 4", "Mouse 5"};
    static const char* const kValues[] = {"", "left", "right", "x1", "x2"};
    int index = 0;
    for (int i = 0; i < 5; ++i) {
        if (*key == kValues[i]) index = i;
    }
    if (!RowSelect(label, &index, kNames, 5)) return false;
    *key = kValues[index];
    return true;
}

namespace {

// Short accent track + value box.
template <typename T>
bool SliderRow(const char* label, T* value, T min, T max, const char* format, ImGuiDataType type, bool integer) {
    const float trackW = 92.0f, boxW = 56.0f, gap = 10.0f;
    const ImVec2 a = RowBegin(label, trackW + gap + boxW, FIELD_H);
    ImGui::PushID(label);
    bool changed = false;

    ImGui::InvisibleButton("##track", ImVec2(trackW, FIELD_H));
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    const ImGuiID id = ImGui::GetItemID();
    const double range = static_cast<double>(max) - static_cast<double>(min);
    if (active && range > 0) {
        const double t = std::clamp((ImGui::GetIO().MousePos.x - a.x - 5) / (trackW - 10), 0.0f, 1.0f);
        double v = static_cast<double>(min) + t * range;
        if (integer) v = std::round(v);
        const T nv = static_cast<T>(v);
        if (nv != *value) {
            *value = nv;
            changed = true;
        }
    }
    const float target = range > 0 ? static_cast<float>((static_cast<double>(*value) - min) / range) : 0.0f;
    const float t = Animate(id, std::clamp(target, 0.0f, 1.0f), 20.0f);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cy = a.y + FIELD_H * 0.5f;
    const float left = a.x + 5, right = a.x + trackW - 5;
    const float x = ImLerp(left, right, t);
    dl->AddRectFilled(ImVec2(left, cy - 2), ImVec2(right, cy + 2), C(TOGGLE_OFF), 2);
    dl->AddRectFilled(ImVec2(left, cy - 2), ImVec2(x, cy + 2), C(ACCENT), 2);
    if (hovered || active) dl->AddCircleFilled(ImVec2(x, cy), 10.0f, C(ACCENT_SOFT), 20);
    dl->AddCircleFilled(ImVec2(x, cy), 5.5f, C(WHITE), 16);

    ImGui::SameLine(0, gap);
    const float speed = integer ? std::max(1.0f, static_cast<float>(range) / 200.0f) : static_cast<float>(range) / 400.0f;
    changed |= ValueBox("##value", type, value, min, max, format, speed, boxW);
    ImGui::PopID();
    RowEnd();
    return changed;
}

} // namespace

bool RowSliderInt(const char* label, int* value, int min, int max, const char* format) {
    return SliderRow<int>(label, value, min, max, format, ImGuiDataType_S32, true);
}

bool RowSliderFloat(const char* label, float* value, float min, float max, const char* format) {
    return SliderRow<float>(label, value, min, max, format, ImGuiDataType_Float, false);
}

bool RowPercent(const char* label, double* value) {
    int pct = static_cast<int>(std::lround(*value * 100.0));
    if (!RowSliderInt(label, &pct, 0, 100, "%d%%")) return false;
    *value = pct / 100.0;
    return true;
}

bool RowRange(const char* label, float* lo, float* hi, float min, float max, const char* format) {
    const float boxW = 56.0f;
    const float dashW = 16.0f;
    RowBegin(label, boxW * 2 + dashW, FIELD_H);
    ImGui::PushID(label);
    const float speed = (max - min) / 400.0f;
    bool changed = ValueBox("##lo", ImGuiDataType_Float, lo, min, max, format, speed, boxW);
    ImGui::SameLine(0, 0);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(dashW, FIELD_H));
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x + 5, p.y + FIELD_H * 0.5f), ImVec2(p.x + dashW - 5, p.y + FIELD_H * 0.5f),
                                        C(TEXT_FAINT));
    ImGui::SameLine(0, 0);
    changed |= ValueBox("##hi", ImGuiDataType_Float, hi, min, max, format, speed, boxW);
    ImGui::PopID();
    RowEnd();
    return changed;
}

bool RowIntPair(const char* label, const char* tagA, int* a, const char* tagB, int* b, int min, int max) {
    const float boxW = 56.0f;
    RowBegin(label, TagWidth(tagA) + boxW + 10 + TagWidth(tagB) + boxW, FIELD_H);
    ImGui::PushID(label);
    Tag(tagA);
    ImGui::SameLine(0, 0);
    bool changed = ValueBox("##a", ImGuiDataType_S32, a, min, max, "%d", 1.0f, boxW);
    ImGui::SameLine(0, 10);
    Tag(tagB);
    ImGui::SameLine(0, 0);
    changed |= ValueBox("##b", ImGuiDataType_S32, b, min, max, "%d", 1.0f, boxW);
    ImGui::PopID();
    RowEnd();
    return changed;
}

bool RowInt(const char* label, int* value, int min, int max, const char* format) {
    const float boxW = 84.0f;
    RowBegin(label, boxW, FIELD_H);
    const bool changed = ValueBox((std::string("##") + label).c_str(), ImGuiDataType_S32, value, min, max, format, 1.0f, boxW);
    RowEnd();
    return changed;
}

bool RowDouble(const char* label, double* value, double min, double max, const char* format, float speed) {
    const float boxW = 84.0f;
    RowBegin(label, boxW, FIELD_H);
    const bool changed =
        ValueBox((std::string("##") + label).c_str(), ImGuiDataType_Double, value, min, max, format, speed, boxW);
    RowEnd();
    return changed;
}

bool RowText(const char* label, std::string* value, const char* hint, float width) {
    RowBegin(label, width, FIELD_H);
    ImGui::PushFont(GetFonts().caption);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10, (FIELD_H - GetFonts().caption->FontSize) * 0.5f));
    ImGui::SetNextItemWidth(width);
    const std::string id = std::string("##") + label;
    const bool changed = hint ? ImGui::InputTextWithHint(id.c_str(), hint, value) : ImGui::InputText(id.c_str(), value);
    ImGui::PopStyleVar();
    ImGui::PopFont();
    RowEnd();
    return changed;
}

bool RowButton(const char* label, const char* text, bool enabled) {
    ImFont* f = GetFonts().caption;
    const float w = TextSize(f, text).x + 28.0f;
    const ImVec2 a = RowBegin(label, w, FIELD_H);
    ImGui::PushID(label);
    bool clicked = ImGui::InvisibleButton("##button", ImVec2(w, FIELD_H));
    const bool hovered = enabled && ImGui::IsItemHovered();
    if (!enabled) clicked = false;
    ImGui::GetWindowDrawList()->AddRectFilled(a, ImVec2(a.x + w, a.y + FIELD_H), C(hovered ? RAISED_HOVER : CONTROL), RADIUS);
    const ImVec2 ts = TextSize(f, text);
    TextAt(f, ImVec2(a.x + (w - ts.x) * 0.5f, a.y + (FIELD_H - ts.y) * 0.5f), enabled ? (hovered ? TEXT_STRONG : TEXT) : TEXT_FAINT,
           text);
    ImGui::PopID();
    RowEnd();
    return clicked;
}

void RowValue(const char* label, const char* value, ImU32 color, ImU32 dot) {
    ImFont* f = GetFonts().caption;
    const ImVec2 vs = TextSize(f, value);
    const float w = vs.x + (dot ? 16.0f : 0.0f);
    const ImVec2 a = RowBegin(label, w, FIELD_H);
    float x = a.x;
    if (dot) {
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(x + 4, a.y + FIELD_H * 0.5f), 3.5f, C(dot), 12);
        x += 16;
    }
    TextAt(f, ImVec2(x, a.y + (FIELD_H - vs.y) * 0.5f), color, value);
    RowEnd();
}

// ============================================================================
// richer items
// ============================================================================

namespace {

// Segmented control body (used by RowSegmented).
bool SegmentedBody(const char* id, int* index, const char* const* items, int count, float w) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = FIELD_H;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), C(CONTROL), RADIUS);
    ImFont* f = GetFonts().caption;
    bool changed = false;
    const float segW = w / count;
    ImGui::PushID(id);
    for (int i = 0; i < count; ++i) {
        const ImVec2 a(p.x + segW * i, p.y), b(p.x + segW * (i + 1), p.y + h);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##seg", ImVec2(segW, h)) && *index != i) {
            *index = i;
            changed = true;
        }
        const bool hovered = ImGui::IsItemHovered();
        const float t = Animate(ImGui::GetItemID(), *index == i ? 1.0f : 0.0f, 18.0f);
        ImGui::PopID();
        if (t > 0.01f) {
            dl->AddRectFilled(ImVec2(a.x + 2, a.y + 2), ImVec2(b.x - 2, b.y - 2), C(Mix(CONTROL, ACCENT, t)), RADIUS - 1);
        } else if (hovered) {
            dl->AddRectFilled(ImVec2(a.x + 2, a.y + 2), ImVec2(b.x - 2, b.y - 2), C(HOVER), RADIUS - 1);
        }
        const ImVec2 ts = TextSize(f, items[i]);
        dl->PushClipRect(a, b, true);
        TextAt(f, ImVec2(a.x + (segW - ts.x) * 0.5f, a.y + (h - ts.y) * 0.5f), *index == i ? WHITE : (hovered ? TEXT : TEXT_MUTED),
               items[i]);
        dl->PopClipRect();
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(w, h));
    return changed;
}

void DashedCircle(ImDrawList* dl, ImVec2 c, float r, ImU32 color, float thickness) {
    const int dashes = std::max(12, static_cast<int>(r * 0.6f));
    const float step = IM_PI * 2.0f / dashes;
    for (int i = 0; i < dashes; i += 1) {
        if (i % 2) continue;
        dl->PathArcTo(c, r, step * i, step * (i + 1), 6);
        dl->PathStroke(color, 0, thickness);
    }
}

} // namespace

bool RowSegmented(const char* label, int* index, const char* const* items, int count, float width) {
    RowBegin(label, width, FIELD_H);
    const bool changed = SegmentedBody(label, index, items, count, width);
    RowEnd();
    return changed;
}

bool RowKeyBind(const char* label, std::string* key) {
    static const struct {
        int vk;
        const char* value;
        const char* name;
    } kButtons[] = {{VK_LBUTTON, "left", "Left mouse"},
                    {VK_RBUTTON, "right", "Right mouse"},
                    {VK_XBUTTON1, "x1", "Mouse 4"},
                    {VK_XBUTTON2, "x2", "Mouse 5"}};

    const float cw = 150.0f;
    const ImVec2 a = RowBegin(label, cw, FIELD_H);
    ImGui::PushID(label);
    const bool clicked = ImGui::InvisibleButton("##bind", ImVec2(cw, FIELD_H));
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetTooltip("Click, then press a mouse button. Backspace clears, Esc cancels.");

    // 0 idle, 1 waiting for the click's release, 2 listening
    ImGuiStorage* st = ImGui::GetStateStorage();
    const ImGuiID stateId = ImGui::GetID("##state");
    int state = st->GetInt(stateId, 0);
    if (clicked) state = 1;
    if (state == 1 && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) state = 2;
    bool changed = false;
    if (state == 2) {
        for (const auto& b : kButtons) {
            if (::GetAsyncKeyState(b.vk) & 0x8000) {
                if (*key != b.value) {
                    *key = b.value;
                    changed = true;
                }
                state = 0;
                break;
            }
        }
        if (state == 2 && ImGui::IsKeyPressed(ImGuiKey_Escape)) state = 0;
        if (state == 2 && (ImGui::IsKeyPressed(ImGuiKey_Backspace) || ImGui::IsKeyPressed(ImGuiKey_Delete))) {
            changed = !key->empty();
            key->clear();
            state = 0;
        }
    }
    st->SetInt(stateId, state);

    const bool listening = state != 0;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, ImVec2(a.x + cw, a.y + FIELD_H), C(listening ? ACCENT_SOFT : (hovered ? RAISED_HOVER : CONTROL)), RADIUS);
    if (listening) dl->AddRect(a, ImVec2(a.x + cw, a.y + FIELD_H), C(ACCENT), RADIUS);
    ImFont* f = GetFonts().caption;
    const char* text = "None";
    for (const auto& b : kButtons) {
        if (*key == b.value) text = b.name;
    }
    if (listening) text = "Press a button\xe2\x80\xa6";
    const ImVec2 ts = TextSize(f, text);
    TextAt(f, ImVec2(a.x + 10, a.y + (FIELD_H - ts.y) * 0.5f), listening ? ACCENT_HOVER : (key->empty() ? TEXT_FAINT : TEXT), text);
    // small mouse glyph on the right
    const float mx = a.x + cw - 18, my = a.y + FIELD_H * 0.5f;
    dl->AddRect(ImVec2(mx - 5, my - 7), ImVec2(mx + 5, my + 7), C(listening ? ACCENT : TEXT_MUTED), 5.0f, 0, 1.2f);
    dl->AddLine(ImVec2(mx, my - 6), ImVec2(mx, my - 2), C(listening ? ACCENT : TEXT_MUTED), 1.2f);
    ImGui::PopID();
    RowEnd();
    return changed;
}

void RowNotice(const char* icon, ImU32 iconColor, const char* text, const char* detail) {
    const ImVec2 p = RowBegin("##notice", 0.0f, FIELD_H);
    (void)p;
    const ImVec2 o = g_rowOrigin;
    ImFont* f = GetFonts().caption;
    const float cy = o.y + ROW_H * 0.5f;
    float x = o.x;
    if (icon) {
        const ImVec2 is = TextSize(f, icon);
        TextAt(f, ImVec2(x, cy - is.y * 0.5f), iconColor, icon);
        x += is.x + 8;
    }
    float right = o.x + g_rowWidth;
    if (detail && *detail) {
        const ImVec2 ds = TextSize(f, detail);
        TextAt(f, ImVec2(right - ds.x, cy - ds.y * 0.5f), TEXT_FAINT, detail);
        right -= ds.x + 10;
    }
    const ImVec2 ts = TextSize(f, text);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(ImVec2(x, o.y), ImVec2(right, o.y + ROW_H), true);
    TextAt(f, ImVec2(x, cy - ts.y * 0.5f), TEXT_MUTED, text);
    dl->PopClipRect();
    RowEnd();
}

void FovPreview(int captureSize, int fov, int dynamicFov, bool dynamicOn) {
    const float boxSize = 104.0f;
    const float rowH = boxSize + 20.0f;
    RowBegin("##fov_preview", 0.0f, boxSize, rowH);
    const ImVec2 o = g_rowOrigin;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(o.x, o.y + 10), b(a.x + boxSize, a.y + boxSize);
    const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    const float scale = boxSize / std::max(1, captureSize);

    dl->AddRectFilled(a, b, C(STAGE), RADIUS + 2);
    dl->AddRect(a, b, C(BORDER_STRONG), RADIUS + 2);
    dl->PushClipRect(a, b, true);
    // grid
    for (int i = 1; i < 4; ++i) {
        const float g = boxSize * i / 4.0f;
        dl->AddLine(ImVec2(a.x + g, a.y), ImVec2(a.x + g, b.y), C(Rgb(0xFF, 0xFF, 0xFF, 0x08)));
        dl->AddLine(ImVec2(a.x, a.y + g), ImVec2(b.x, a.y + g), C(Rgb(0xFF, 0xFF, 0xFF, 0x08)));
    }
    const float r = fov * 0.5f * scale;
    dl->AddCircleFilled(c, r, C(ACCENT_SOFT), 48);
    dl->AddCircle(c, r, C(ACCENT), 48, 1.5f);
    if (dynamicOn) DashedCircle(dl, c, dynamicFov * 0.5f * scale, C(WARN), 1.4f);
    dl->AddLine(ImVec2(c.x - 4, c.y), ImVec2(c.x + 4, c.y), C(TEXT_STRONG));
    dl->AddLine(ImVec2(c.x, c.y - 4), ImVec2(c.x, c.y + 4), C(TEXT_STRONG));
    dl->PopClipRect();

    // legend
    const float lx = b.x + 18;
    char buf[64];
    snprintf(buf, sizeof(buf), "%d px", fov);
    TextAt(GetFonts().title, ImVec2(lx, a.y + 8), TEXT_STRONG, buf);
    snprintf(buf, sizeof(buf), "of %d px capture area", captureSize);
    TextAt(GetFonts().caption, ImVec2(lx, a.y + 36), TEXT_MUTED, buf);
    float ly = a.y + 64;
    dl->AddCircleFilled(ImVec2(lx + 4, ly + 7), 4.0f, C(ACCENT), 12);
    TextAt(GetFonts().caption, ImVec2(lx + 14, ly), TEXT_MUTED, "Field of view");
    if (dynamicOn) {
        ly += 20;
        dl->AddCircle(ImVec2(lx + 4, ly + 7), 4.0f, C(WARN), 12, 1.4f);
        snprintf(buf, sizeof(buf), "Dynamic  %d px", dynamicFov);
        TextAt(GetFonts().caption, ImVec2(lx + 14, ly), TEXT_MUTED, buf);
    }
    if (fov > captureSize) {
        TextAt(GetFonts().caption, ImVec2(lx, b.y - 16), WARN, "Larger than the capture area");
    }
    RowEnd();
}

bool OffsetPad(const char* label, int* x, int* y, int range) {
    const float padW = 108.0f, padH = 76.0f, boxW = 56.0f;
    const float width = padW + 14 + TagWidth("X") + boxW;
    const ImVec2 a = RowBegin(label, width, padH, padH + 16);
    ImGui::PushID(label);
    bool changed = false;

    ImGui::InvisibleButton("##pad", ImVec2(padW, padH));
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    if (active) {
        const ImVec2 m = ImGui::GetIO().MousePos;
        const int nx = static_cast<int>(std::lround(std::clamp((m.x - a.x) / padW * 2.0f - 1.0f, -1.0f, 1.0f) * range));
        const int ny = static_cast<int>(std::lround(std::clamp((m.y - a.y) / padH * 2.0f - 1.0f, -1.0f, 1.0f) * range));
        if (nx != *x || ny != *y) {
            *x = nx;
            *y = ny;
            changed = true;
        }
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        changed |= *x != 0 || *y != 0;
        *x = *y = 0;
    }
    if (hovered) ImGui::SetTooltip("Drag to move the aim point. Double-click to reset.");

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 b(a.x + padW, a.y + padH);
    const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    dl->AddRectFilled(a, b, C(STAGE), RADIUS + 2);
    dl->AddRect(a, b, C(hovered || active ? BORDER_HOVER : BORDER_STRONG), RADIUS + 2);
    dl->AddLine(ImVec2(a.x + 6, c.y), ImVec2(b.x - 6, c.y), C(Rgb(0xFF, 0xFF, 0xFF, 0x14)));
    dl->AddLine(ImVec2(c.x, a.y + 6), ImVec2(c.x, b.y - 6), C(Rgb(0xFF, 0xFF, 0xFF, 0x14)));
    const ImVec2 dot(c.x + (*x / static_cast<float>(range)) * padW * 0.5f, c.y + (*y / static_cast<float>(range)) * padH * 0.5f);
    dl->AddLine(c, dot, C(ACCENT), 1.2f);
    if (active || hovered) dl->AddCircleFilled(dot, 9.0f, C(ACCENT_SOFT), 16);
    dl->AddCircleFilled(dot, 4.5f, C(WHITE), 16);

    // X / Y boxes stacked on the right
    const ImVec2 bx(a.x + padW + 14, a.y + (padH - FIELD_H * 2 - 6) * 0.5f);
    ImGui::SetCursorScreenPos(bx);
    Tag("X");
    ImGui::SameLine(0, 0);
    changed |= ValueBox("##x", ImGuiDataType_S32, x, -range, range, "%d", 1.0f, boxW);
    ImGui::SetCursorScreenPos(ImVec2(bx.x, bx.y + FIELD_H + 6));
    Tag("Y");
    ImGui::SameLine(0, 0);
    changed |= ValueBox("##y", ImGuiDataType_S32, y, -range, range, "%d", 1.0f, boxW);
    ImGui::PopID();
    RowEnd();
    return changed;
}

bool PatternEditor(const char* id, std::vector<int32_t>* pattern, int stepMs) {
    ImGui::PushID(id);
    bool changed = false;
    const float w = ImGui::GetContentRegionAvail().x;
    const float chartH = 150.0f;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* cf = GetFonts().caption;

    // Fixed scale while editing so bars don't jump under the cursor.
    ImGuiStorage* st = ImGui::GetStateStorage();
    const ImGuiID scaleId = ImGui::GetID("##scale");
    int peak = 1;
    for (int32_t v : *pattern) peak = std::max(peak, std::abs(v));
    int scale = st->GetInt(scaleId, 0);
    const bool editing = ImGui::IsMouseDown(ImGuiMouseButton_Left) && ImGui::IsWindowFocused();
    if (scale == 0 || (!editing && (peak > scale || peak * 3 < scale))) {
        scale = std::max(8, static_cast<int>(std::ceil(peak * 1.4 / 4.0)) * 4);  // multiple of 4: whole-number gridlines
        st->SetInt(scaleId, scale);
    }

    const float axisW = 26.0f;
    const ImVec2 a(o.x + axisW, o.y + 4), b(o.x + w, o.y + 4 + chartH);
    dl->AddRectFilled(ImVec2(o.x, o.y + 4), b, C(STAGE), RADIUS + 2);
    for (int i = 0; i <= 4; ++i) {
        const float y = b.y - 10 - (chartH - 20) * i / 4.0f;
        dl->AddLine(ImVec2(a.x, y), ImVec2(b.x - 8, y), C(Rgb(0xFF, 0xFF, 0xFF, i == 0 ? 0x18 : 0x09)));
        char lbl[16];
        snprintf(lbl, sizeof(lbl), "%d", scale * i / 4);
        const ImVec2 ls = TextSize(cf, lbl);
        TextAt(cf, ImVec2(o.x + axisW - 6 - ls.x, y - ls.y * 0.5f), TEXT_FAINT, lbl);
    }

    const int n = static_cast<int>(pattern->size());
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton("##chart", ImVec2(b.x - a.x, chartH));
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    const float plotL = a.x + 6, plotR = b.x - 12, baseY = b.y - 10, topY = a.y + 10;
    if (n > 0) {
        const float step = (plotR - plotL) / n;
        const float barW = std::clamp(step - 4.0f, 3.0f, 22.0f);
        const ImVec2 m = ImGui::GetIO().MousePos;
        const int hoverIdx = (hovered || active) ? std::clamp(static_cast<int>((m.x - plotL) / step), 0, n - 1) : -1;
        if (active && hoverIdx >= 0) {
            const int v = static_cast<int>(std::lround(std::clamp((baseY - m.y) / (baseY - topY), 0.0f, 1.0f) * scale));
            if ((*pattern)[hoverIdx] != v) {
                (*pattern)[hoverIdx] = v;
                changed = true;
            }
        }
        for (int i = 0; i < n; ++i) {
            const int v = (*pattern)[i];
            const float bh = std::max(2.0f, (baseY - topY) * std::min(1.0f, std::abs(v) / static_cast<float>(scale)));
            const float x = plotL + step * i + (step - barW) * 0.5f;
            const bool hot = i == hoverIdx;
            dl->AddRectFilled(ImVec2(x, baseY - bh), ImVec2(x + barW, baseY), C(hot ? ACCENT_HOVER : (v >= 0 ? ACCENT : WARN)),
                              3.0f, ImDrawFlags_RoundCornersTop);
            if (hot) {
                char tip[32];
                snprintf(tip, sizeof(tip), "%d", v);
                const ImVec2 ts = TextSize(cf, tip);
                TextAt(cf, ImVec2(x + barW * 0.5f - ts.x * 0.5f, baseY - bh - ts.y - 3), TEXT_STRONG, tip);
            }
        }
        if (hovered && !active) ImGui::SetTooltip("Step %d of %d. Drag up/down to change.", hoverIdx + 1, n);
    } else {
        const char* t = "Add steps, then drag the bars to shape the pattern";
        const ImVec2 ts = TextSize(cf, t);
        TextAt(cf, ImVec2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), TEXT_FAINT, t);
    }

    // toolbar: add / remove / clear + summary
    ImGui::SetCursorScreenPos(ImVec2(o.x, b.y + 10));
    if (Button(Kind::Default, "+ Step", 70)) {
        pattern->push_back(pattern->empty() ? 3 : pattern->back());
        changed = true;
    }
    ImGui::SameLine(0, 6);
    if (Button(Kind::Default, "- Step", 70, n > 0)) {
        pattern->pop_back();
        changed = true;
    }
    ImGui::SameLine(0, 6);
    if (Button(Kind::Default, "Clear", 64, n > 0)) {
        pattern->clear();
        changed = true;
    }
    char summary[96];
    snprintf(summary, sizeof(summary), "%d steps \xc2\xb7 %.2f s \xc2\xb7 peak %d", n, n * stepMs / 1000.0, n ? peak : 0);
    const ImVec2 ss = TextSize(cf, summary);
    TextAt(cf, ImVec2(o.x + w - ss.x, b.y + 10 + (30 - ss.y) * 0.5f), TEXT_FAINT, summary);
    ImGui::SetCursorScreenPos(ImVec2(o.x, b.y + 10));
    ImGui::Dummy(ImVec2(w, 30 + 12));
    ImGui::PopID();
    return changed;
}

bool Tiles(const char* id, int* index, const Tile* tiles, int count, int columns) {
    ImGui::PushID(id);
    bool changed = false;
    const float w = ImGui::GetContentRegionAvail().x;
    const float gap = 8.0f, h = 56.0f;
    const float tw = (w - gap * (columns - 1)) / columns;
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto& fonts = GetFonts();
    const int rows = (count + columns - 1) / columns;
    for (int i = 0; i < count; ++i) {
        const int r = i / columns, col = i % columns;
        const ImVec2 a(o.x + col * (tw + gap), o.y + 4 + r * (h + gap));
        const ImVec2 b(a.x + tw, a.y + h);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##tile", ImVec2(tw, h)) && *index != i) {
            *index = i;
            changed = true;
        }
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool sel = *index == i;
        dl->AddRectFilled(a, b, C(sel ? ACCENT_SOFT : (hovered ? HOVER : CONTROL)), 10.0f);
        if (sel) dl->AddRect(a, b, C(ACCENT), 10.0f, 0, 1.5f);
        dl->PushClipRect(ImVec2(a.x + 12, a.y), ImVec2(b.x - 10, b.y), true);
        TextAt(fonts.semibold, ImVec2(a.x + 12, a.y + 9), sel ? TEXT_STRONG : TEXT, tiles[i].title);
        TextAt(fonts.caption, ImVec2(a.x + 12, a.y + 30), sel ? TEXT : TEXT_MUTED, tiles[i].description);
        dl->PopClipRect();
        if (sel) dl->AddCircleFilled(ImVec2(b.x - 14, a.y + 16), 4.0f, C(ACCENT), 12);
    }
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy(ImVec2(w, 4 + rows * (h + gap) + 6));
    ImGui::PopID();
    return changed;
}
} // namespace ui
