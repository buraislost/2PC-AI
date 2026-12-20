#include "Overview.h"

#include <algorithm>
#include <cstdio>

#include "ui/widgets.h"

namespace {

bool Pressed(const std::map<int, bool>& states, int code) {
    const auto it = states.find(code);
    return it != states.end() && it->second;
}

// Row of small key caps that light up while pressed.
void KeyRow(const char* label, const std::pair<const char*, bool>* keys, int count) {
    ImFont* f = theme::GetFonts().caption;
    float total = 0.0f;
    for (int i = 0; i < count; ++i) {
        total += std::max(30.0f, f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, keys[i].first).x + 16.0f) + (i ? 6.0f : 0.0f);
    }
    ImVec2 p = ui::RowBegin(label, total, theme::FIELD_H);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < count; ++i) {
        const ImVec2 ts = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, keys[i].first);
        const float w = std::max(30.0f, ts.x + 16.0f);
        const bool on = keys[i].second;
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + theme::FIELD_H), on ? theme::ACCENT : theme::CONTROL, theme::RADIUS);
        dl->AddText(f, f->FontSize, ImVec2(p.x + (w - ts.x) * 0.5f, p.y + (theme::FIELD_H - ts.y) * 0.5f),
                    on ? theme::WHITE : theme::TEXT_MUTED, keys[i].first);
        p.x += w + 6.0f;
    }
    ui::RowEnd();
}

} // namespace

void Overview::Render(const Data& d) {
    char buf[96];

    ui::BeginColumns("##status");
    ui::NextColumn();
    ui::BeginCard("Pipeline");
    ui::RowValue("Config", d.configState.c_str(), theme::TEXT, d.configColor);
    std::string kmbox = d.kmboxState;
    if (!d.kmboxVersion.empty()) kmbox += "  \xc2\xb7  " + d.kmboxVersion;
    ui::RowValue("Kmbox", kmbox.c_str(), theme::TEXT, d.kmboxColor);
    if (d.captureConnected) {
        snprintf(buf, sizeof(buf), "%.0f fps", d.captureFps);
        ui::RowValue("Capture", buf, theme::TEXT, d.captureFps >= 30.0 ? theme::OK : theme::WARN);
    } else {
        ui::RowValue("Capture", "Offline", theme::TEXT_MUTED, theme::TEXT_FAINT);
    }
    if (d.detectionActive) {
        snprintf(buf, sizeof(buf), "%.2f ms / frame", d.detectionLatencyMs);
        const ImU32 dot = d.detectionLatencyMs <= 5.0 ? theme::OK : (d.detectionLatencyMs <= 10.0 ? theme::WARN : theme::DANGER);
        ui::RowValue("Detection", buf, theme::TEXT, dot);
    } else {
        ui::RowValue("Detection", "Inactive", theme::TEXT_MUTED, theme::TEXT_FAINT);
    }
    if (d.profileName.empty()) {
        ui::RowValue("Active profile", "None", theme::TEXT_MUTED);
    } else {
        snprintf(buf, sizeof(buf), "%s  (%d/%d)", d.profileName.c_str(), d.profileIndex + 1, d.profileCount);
        ui::RowValue("Active profile", buf, theme::TEXT, theme::ACCENT);
    }
    ui::EndCard();

    ui::NextColumn();
    ui::BeginCard("Input monitor");
    const std::pair<const char*, bool> mouse[] = {
        {"L", Pressed(d.buttons, 0)}, {"R", Pressed(d.buttons, 1)}, {"M", Pressed(d.buttons, 2)},
        {"M4", Pressed(d.buttons, 3)}, {"M5", Pressed(d.buttons, 4)},
    };
    KeyRow("Mouse", mouse, 5);
    const std::pair<const char*, bool> keys[] = {
        {"W", Pressed(d.keys, 26)}, {"A", Pressed(d.keys, 4)}, {"S", Pressed(d.keys, 22)},
        {"D", Pressed(d.keys, 7)}, {"Space", Pressed(d.keys, 44)},
    };
    KeyRow("Keys", keys, 5);
    ui::EndCard();

    ui::BeginCard("Hotkeys");
    ui::RowValue("Previous / next profile", "\xe2\x86\x90  \xe2\x86\x92");
    ui::RowValue("Next profile (Kmbox)", "Middle mouse");
    ui::RowValue("Fuser overlay", "Home");
    ui::EndCard();
    ui::EndColumns();
}
