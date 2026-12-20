#include "ConfigEditor.h"

#include <cstdio>
#include <filesystem>
#include <system_error>

#include <imgui.h>

#include "ui/widgets.h"

// ABCurves page: human-like mouse curves from a trained renderer.
// Laid out with the same cards and rows as the Aim / Recoil pages.

namespace {

constexpr std::uintmax_t kBlobBytes = 44484;  // renderer_global_h80.bin

void BlobStatus(const std::string& path) {
    if (path.empty()) {
        ui::RowNotice(theme::icon::WARNING, theme::DANGER, "No renderer file set");
        return;
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    char detail[48];
    if (ec) {
        ui::RowNotice(theme::icon::WARNING, theme::DANGER, "Renderer file not found", "check the path");
    } else if (size != kBlobBytes) {
        std::snprintf(detail, sizeof(detail), "%ju bytes, expected %ju", size, kBlobBytes);
        ui::RowNotice(theme::icon::WARNING, theme::DANGER, "Unexpected file size", detail);
    } else {
        std::snprintf(detail, sizeof(detail), "%ju bytes", size);
        ui::RowNotice(theme::icon::INFO, theme::ACCENT, "Renderer file found", detail);
    }
}

} // namespace

bool ConfigEditor::RenderABCurves(config::RemoteConfig& draft) {
    bool c = false;
    auto& abc = draft.abcurves;

    ui::BeginColumns("##abcurves");
    ui::NextColumn();
    ui::BeginCard("ABCurves");
    ui::Tip("Humanizes aim movement through a trained curve renderer.");
    c |= ui::RowToggle("Enabled", &abc.enabled);
    ImGui::BeginDisabled(!abc.enabled);
    ui::Tip("0% passes raw aim through, 100% applies full humanization.");
    float strengthPct = abc.strength * 100.0f;
    if (ui::RowSliderFloat("Strength", &strengthPct, 0.0f, 100.0f, "%.0f%%")) {
        abc.strength = strengthPct / 100.0f;
        c = true;
    }
    ImGui::EndDisabled();
    ui::EndCard();

    ImGui::BeginDisabled(!abc.enabled);
    ui::BeginCard("Renderer model");
    ui::Tip("Path to renderer_global_h80.bin, relative to the app folder or absolute.");
    c |= ui::RowText("Model file", &abc.blob_path, "renderer_global_h80.bin", 240.0f);
    BlobStatus(abc.blob_path);
    ui::Tip("Apply ABCurves humanization to flash dodge movement.");
    c |= ui::RowToggle("Dodge humanize", &abc.dodge_humanize);
    ui::Tip("Apply ABCurves humanization to aim movement.");
    c |= ui::RowToggle("Aim humanize", &abc.aim_humanize);
    ui::EndCard();
    ImGui::EndDisabled();

    ui::NextColumn();
    ImGui::BeginDisabled(!abc.enabled);
    ui::BeginCard("Timing");
    ui::Tip("Raw mouse ticks observed before humanization starts. Default 256.");
    c |= ui::RowSliderInt("Warm-up ticks", &abc.observe_ticks, 64, 512, "%d");
    ui::Tip("Time between renderer steps. Lower is smoother but uses more CPU. Default 1000 \xc2\xb5s.");
    c |= ui::RowSliderInt("Step interval", &abc.tick_rate_us, 500, 4000, "%d \xc2\xb5s");
    ui::EndCard();
    ImGui::EndDisabled();

    ui::BeginCard("How it works");
    ui::RowNotice(theme::icon::ACTIVITY, theme::ACCENT, "Learns your raw mouse motion during warm-up");
    ui::RowNotice(theme::icon::CHART, theme::ACCENT, "Reshapes each aim movement into a human-like curve");
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.1f kHz", abc.tick_rate_us > 0 ? 1000.0f / abc.tick_rate_us : 0.0f);
    ui::RowNotice(theme::icon::REFRESH, theme::ACCENT, "Steps run at a fixed rate", buf);
    ui::EndCard();
    ui::EndColumns();
    return c;
}
