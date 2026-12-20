#pragma once

// Look and feel: dense dark-navy settings panel. Left navigation rail, top
// toolbar, two-column cards of 37 px rows (label left, compact control right),
// one blue accent. Segoe UI + the Windows Fluent icon font from the system.

#include <imgui.h>

namespace theme {

constexpr ImU32 Rgb(unsigned r, unsigned g, unsigned b, unsigned a = 255) {
    return IM_COL32(r, g, b, a);
}

// Surfaces, darkest to lightest.
inline constexpr ImU32 STAGE        = Rgb(0x09, 0x0B, 0x12);  // preview canvas
inline constexpr ImU32 BAR          = Rgb(0x0B, 0x0D, 0x14);  // toolbar
inline constexpr ImU32 PANEL        = Rgb(0x0D, 0x0F, 0x16);  // window shell / content
inline constexpr ImU32 CARD         = Rgb(0x11, 0x13, 0x1B);
inline constexpr ImU32 SIDEBAR      = Rgb(0x12, 0x15, 0x1E);
inline constexpr ImU32 POPUP        = Rgb(0x15, 0x18, 0x21);
inline constexpr ImU32 CONTROL      = Rgb(0x18, 0x1B, 0x25);  // controls
inline constexpr ImU32 HOVER        = Rgb(0x1E, 0x21, 0x2B);
inline constexpr ImU32 RAISED       = Rgb(0x1E, 0x21, 0x2B);
inline constexpr ImU32 RAISED_HOVER = Rgb(0x27, 0x2B, 0x36);
inline constexpr ImU32 SELECTED     = Rgb(0x27, 0x2B, 0x36);

inline constexpr ImU32 BORDER        = Rgb(0x20, 0x23, 0x2E);
inline constexpr ImU32 BORDER_STRONG = Rgb(0x2A, 0x2E, 0x3A);
inline constexpr ImU32 BORDER_HOVER  = Rgb(0x3A, 0x3F, 0x4D);

inline constexpr ImU32 TEXT        = Rgb(0xD9, 0xDB, 0xE2);
inline constexpr ImU32 TEXT_STRONG = Rgb(0xF2, 0xF3, 0xF6);
inline constexpr ImU32 TEXT_MUTED  = Rgb(0x92, 0x96, 0xA2);
inline constexpr ImU32 TEXT_FAINT  = Rgb(0x5E, 0x63, 0x70);

inline constexpr ImU32 ACCENT       = Rgb(0x4E, 0x83, 0xFF);
inline constexpr ImU32 ACCENT_HOVER = Rgb(0x66, 0xA4, 0xFF);
inline constexpr ImU32 ACCENT_SOFT  = Rgb(0x4E, 0x83, 0xFF, 0x2A);
inline constexpr ImU32 TOGGLE_OFF   = Rgb(0x2C, 0x30, 0x3B);
inline constexpr ImU32 KNOB_OFF     = Rgb(0x84, 0x90, 0x9C);
inline constexpr ImU32 OK           = Rgb(0x3F, 0xC7, 0x6A);
inline constexpr ImU32 WARN         = Rgb(0xE0, 0xA8, 0x2E);
inline constexpr ImU32 DANGER       = Rgb(0xEF, 0x55, 0x5A);
inline constexpr ImU32 DANGER_HOVER = Rgb(0xF2, 0x6B, 0x70);
inline constexpr ImU32 WHITE        = Rgb(0xFF, 0xFF, 0xFF);

// Metrics: the reference panel at ~1.15x.
inline constexpr float RADIUS       = 6.0f;   // controls
inline constexpr float CARD_RADIUS  = 15.0f;  // cards
inline constexpr float SHELL_RADIUS = 16.0f;  // window shell
inline constexpr float SHADOW       = 16.0f;  // transparent window margin holding the shell shadow
inline constexpr float NAV_RADIUS   = 7.0f;   // navigation items
inline constexpr float ROW_H        = 42.0f;  // setting rows
inline constexpr float HEADER_H     = 38.0f;
inline constexpr float FIELD_H      = 27.0f;  // selects, inputs, value boxes

inline ImVec4 Vec(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

// Segoe Fluent Icons / Segoe MDL2 Assets code points (UTF-8).
namespace icon {
inline constexpr const char* ADD           = "\xee\x9c\x90"; // E710
inline constexpr const char* CLOSE         = "\xee\x9c\x91"; // E711
inline constexpr const char* DELETE_       = "\xee\x9d\x8d"; // E74D
inline constexpr const char* COPY          = "\xee\xa3\x88"; // E8C8
inline constexpr const char* UP            = "\xee\x9d\x8a"; // E74A
inline constexpr const char* DOWN          = "\xee\x9d\x8b"; // E74B
inline constexpr const char* CHEVRON_LEFT  = "\xee\x9d\xab"; // E76B
inline constexpr const char* CHEVRON_RIGHT = "\xee\x9d\xac"; // E76C
inline constexpr const char* CHEVRON_DOWN  = "\xee\x9c\x8d"; // E70D
inline constexpr const char* MONITOR       = "\xee\x9f\xb4"; // E7F4
inline constexpr const char* VIDEO         = "\xee\x9c\x94"; // E714
inline constexpr const char* HOME          = "\xee\xa0\x8f"; // E80F
inline constexpr const char* PEOPLE        = "\xee\x9c\x96"; // E716
inline constexpr const char* PERSON        = "\xee\x9d\xbb"; // E77B
inline constexpr const char* VIEW          = "\xee\xa2\x90"; // E890
inline constexpr const char* USB           = "\xee\xa2\x8e"; // E88E
inline constexpr const char* GAME          = "\xee\x9f\xbc"; // E7FC
inline constexpr const char* TARGET        = "\xef\x89\xb2"; // F272
inline constexpr const char* LIGHTNING     = "\xee\xa5\x85"; // E945
inline constexpr const char* CHART         = "\xee\xa7\x92"; // E9D2
inline constexpr const char* CHIP          = "\xee\xa5\x90"; // E950
inline constexpr const char* ACTIVITY      = "\xee\xa7\x99"; // E9D9
inline constexpr const char* SETTINGS      = "\xee\x9c\x93"; // E713
inline constexpr const char* INFO          = "\xee\xa5\x86"; // E946
inline constexpr const char* WARNING       = "\xee\x9e\xba"; // E7BA
inline constexpr const char* CHECK         = "\xee\x9c\xbe"; // E73E
inline constexpr const char* REFRESH       = "\xee\x9c\xac"; // E72C
inline constexpr const char* PIN           = "\xee\x9c\x98"; // E718
inline constexpr const char* UNPIN         = "\xee\x9d\xba"; // E77A
inline constexpr const char* CHROME_MIN    = "\xee\xa4\xa1"; // E921
inline constexpr const char* CHROME_CLOSE  = "\xee\xa2\xbb"; // E8BB
inline constexpr const char* STEALTH_ON   = "\xee\xd3\x89"; // ED09  (ShieldLock / ProtectDocument)
inline constexpr const char* STEALTH_OFF  = "\xee\x9c\x96"; // E716  (People / visible)
} // namespace icon

struct Fonts {
    ImFont* body = nullptr;     // 14.5 px Segoe UI (+ icons)
    ImFont* semibold = nullptr; // 14.5 px Segoe UI Semibold (+ icons): row labels, nav
    ImFont* strong = nullptr;   // 17 px Segoe UI Bold: brand, monogram
    ImFont* caption = nullptr;  // 13 px Segoe UI (+ icons): control values, secondary text
    ImFont* header = nullptr;   // 10.5 px Segoe UI Semibold: uppercase eyebrows
    ImFont* title = nullptr;    // 20 px Segoe UI Semibold
    ImFont* chrome = nullptr;   // 11 px icons only (window buttons)
};

// Loads fonts and applies the style. Call once after ImGui::CreateContext()
// and before the first frame.
void Apply();
// Style only, for additional ImGui contexts that share the first one's font atlas.
void ApplyStyle();
const Fonts& GetFonts();

} // namespace theme
