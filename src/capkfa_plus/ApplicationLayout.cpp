// Application UI layout. The window is transparent; the UI draws a rounded
// shell with a soft shadow, then: sidebar (monogram, grouped navigation,
// device bar), toolbar (pills, window buttons), content pages.

#include "Application.h"

#include <algorithm>
#include <cstdio>

#include <imgui.h>
#include <imgui_internal.h>

#include "ui/theme.h"
#include "ui/widgets.h"

extern HWND g_hWnd;

namespace {

constexpr float kSidebarW = 182.0f;
constexpr float kToolbarH = 62.0f;
constexpr float kBrandH = 64.0f;
constexpr float kDeviceBarH = 50.0f;
constexpr float kChromeBtn = 32.0f;
constexpr float kPillH = 32.0f;

ImU32 KmboxColor(KmboxStatus status) {
    switch (status) {
        case KmboxStatus::Connected: return theme::OK;
        case KmboxStatus::Connecting: return theme::WARN;
        case KmboxStatus::Error: return theme::DANGER;
        default: return theme::TEXT_FAINT;
    }
}

ImVec2 TextSize(ImFont* f, const char* t) {
    return f->CalcTextSizeA(f->FontSize, FLT_MAX, 0.0f, t);
}

// Transparent child covering a rect (backgrounds are drawn by the shell).
void BeginRegion(const char* id, ImVec2 pos, ImVec2 size) {
    ImGui::SetCursorScreenPos(pos);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild(id, size, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
}

// Soft shadow (stacked translucent rounded rects, slightly lowered) + shell fill.
void DrawShell(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 fill) {
    const int layers = static_cast<int>(theme::SHADOW);
    for (int i = layers; i >= 1; --i) {
        const float k = 1.0f - static_cast<float>(i) / layers;
        const int alpha = static_cast<int>(7.0f * k * k + 1.0f);
        const float grow = static_cast<float>(i) - 2.0f;
        dl->AddRectFilled(ImVec2(a.x - grow, a.y - grow + 3), ImVec2(b.x + grow, b.y + grow + 3), IM_COL32(0, 0, 0, alpha),
                          theme::SHELL_RADIUS + grow);
    }
    dl->AddRectFilled(a, b, fill, theme::SHELL_RADIUS);
}

// Window button: plain glyph, rounded highlight on hover.
bool ChromeButton(const char* id, const char* glyph, ImVec2 pos, bool danger, bool active = false) {
    ImGui::SetCursorScreenPos(pos);
    const ImVec2 size(kChromeBtn, kChromeBtn);
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hovered) dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), danger ? theme::DANGER : theme::HOVER, 8.0f);
    ImFont* f = theme::GetFonts().chrome;
    const ImVec2 ts = TextSize(f, glyph);
    const ImU32 color = hovered ? (danger ? theme::WHITE : theme::TEXT_STRONG) : (active ? theme::ACCENT : theme::TEXT_MUTED);
    dl->AddText(f, f->FontSize, ImVec2(pos.x + (size.x - ts.x) * 0.5f, pos.y + (size.y - ts.y) * 0.5f), color, glyph);
    return clicked;
}

// Toolbar pill (non-interactive): optional icon, text, optional dot.
ImVec2 Pill(ImDrawList* dl, ImVec2 pos, const char* icon, const char* text, ImU32 dot = 0, ImU32 textColor = theme::TEXT) {
    const auto& fonts = theme::GetFonts();
    ImFont* f = fonts.semibold;
    const ImVec2 ts = TextSize(f, text);
    float w = ts.x + 28.0f;
    if (icon) w += 24.0f;
    if (dot) w += 14.0f;
    const ImVec2 b(pos.x + w, pos.y + kPillH);
    dl->AddRectFilled(pos, b, theme::SIDEBAR, 7.0f);
    dl->AddRect(pos, b, theme::BORDER, 7.0f);
    float x = pos.x + 14;
    if (icon) {
        const ImVec2 is = TextSize(fonts.body, icon);
        dl->AddText(fonts.body, fonts.body->FontSize, ImVec2(x, pos.y + (kPillH - is.y) * 0.5f - 1), theme::TEXT_MUTED, icon);
        x += 24;
    }
    if (dot) {
        dl->AddCircleFilled(ImVec2(x + 3, pos.y + kPillH * 0.5f), 3.5f, dot, 12);
        x += 14;
    }
    dl->AddText(f, f->FontSize, ImVec2(x, pos.y + (kPillH - ts.y) * 0.5f - 1), textColor, text);
    return b;
}

} // namespace

// ============================================================================
// Window chrome
// ============================================================================

bool Application::IsCaptionHit(POINT p) const {
    auto inside = [&](const ImVec4& r) { return p.x >= r.x && p.x < r.z && p.y >= r.y && p.y < r.w; };
    for (const auto& r : noDragRects_) {
        if (inside(r)) return false;
    }
    for (const auto& r : captionRects_) {
        if (inside(r)) return true;
    }
    return false;
}

void Application::AddNoDragRect(ImVec2 min, ImVec2 max) {
    const ImVec2 o = ImGui::GetMainViewport()->Pos;
    noDragRects_.emplace_back(min.x - o.x, min.y - o.y, max.x - o.x, max.y - o.y);
}

void Application::SetPage(Page page) {
    if (page_ == page) return;
    page_ = page;
    pageChangedAt_ = std::chrono::steady_clock::now();
}

// ============================================================================
// Main window
// ============================================================================

void Application::Render() {
    captionRects_.clear();
    noDragRects_.clear();

    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar(2);

    // Shell inside the transparent shadow margin
    const ImVec2 a(vp->Pos.x + theme::SHADOW, vp->Pos.y + theme::SHADOW);
    const ImVec2 b(vp->Pos.x + vp->Size.x - theme::SHADOW, vp->Pos.y + vp->Size.y - theme::SHADOW);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    DrawShell(dl, a, b, theme::PANEL);
    dl->AddRectFilled(a, ImVec2(a.x + kSidebarW, b.y), theme::SIDEBAR, theme::SHELL_RADIUS, ImDrawFlags_RoundCornersLeft);
    dl->AddRectFilled(ImVec2(a.x + kSidebarW, a.y), ImVec2(b.x, a.y + kToolbarH), theme::BAR, theme::SHELL_RADIUS,
                      ImDrawFlags_RoundCornersTopRight);
    dl->AddLine(ImVec2(a.x + kSidebarW - 0.5f, a.y), ImVec2(a.x + kSidebarW - 0.5f, b.y), theme::BORDER);
    dl->AddLine(ImVec2(a.x + kSidebarW, a.y + kToolbarH - 0.5f), ImVec2(b.x, a.y + kToolbarH - 0.5f), theme::BORDER);
    dl->AddRect(a, b, theme::BORDER_STRONG, theme::SHELL_RADIUS);

    RenderSidebar(a, ImVec2(kSidebarW, b.y - a.y));
    RenderToolbar(ImVec2(a.x + kSidebarW, a.y), ImVec2(b.x - a.x - kSidebarW, kToolbarH));
    RenderContent(ImVec2(a.x + kSidebarW, a.y + kToolbarH), ImVec2(b.x - a.x - kSidebarW, b.y - a.y - kToolbarH));
    ImGui::End();

    textInputActive_.store(ImGui::GetIO().WantTextInput);
    CommitPendingEdits();
}

void Application::RenderSidebar(ImVec2 pos, ImVec2 size) {
    BeginRegion("##sidebar", pos, size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto& fonts = theme::GetFonts();
    const ImVec2 vo = ImGui::GetMainViewport()->Pos;

    // ---- brand: accent monogram, name, subtitle (drags the window)
    {
        ImFont* sf = fonts.strong;
        dl->AddText(sf, sf->FontSize, ImVec2(pos.x + 18, pos.y + 21), theme::ACCENT, "C+");
        dl->AddText(sf, sf->FontSize, ImVec2(pos.x + 52, pos.y + 15), theme::TEXT_STRONG, "CapkfaPlus");
        ImFont* hf = fonts.header;
        dl->AddText(hf, hf->FontSize, ImVec2(pos.x + 53, pos.y + 37), theme::TEXT_FAINT, "Aim assist suite");
        captionRects_.emplace_back(pos.x - vo.x, pos.y - vo.y, pos.x + size.x - vo.x, pos.y + kBrandH - vo.y);
    }

    // ---- navigation
    struct Item {
        Page page;
        const char* icon;
        const char* label;
    };
    struct Group {
        const char* title;
        std::initializer_list<Item> items;
    };
    const Group groups[] = {
        {"Assist", {{Page::Aim, theme::icon::TARGET, "Aim"}, {Page::Flick, theme::icon::LIGHTNING, "Magnet"},
                    {Page::Recoil, theme::icon::CHART, "Recoil"}}},
        {"Curves", {{Page::ABCurves, theme::icon::CHART, "ABCurves"}}},
        {"System", {{Page::Detection, theme::icon::CHIP, "Detection"}, {Page::Devices, theme::icon::USB, "Devices"}}},
        {"Info", {{Page::Status, theme::icon::ACTIVITY, "Status"}, {Page::Preview, theme::icon::VIDEO, "Preview"}}},
    };

    ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + kBrandH - 8));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(9, 0));
    ImGui::BeginChild("##nav", ImVec2(size.x, size.y - kBrandH - kDeviceBarH - 14), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 3));
    for (const auto& g : groups) {
        ImGui::Dummy(ImVec2(0, 10));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 6);
        ui::Eyebrow(g.title);
        for (const auto& item : g.items) {
            const ImU32 dot = item.page == Page::Devices ? KmboxColor(backgroundManager_->GetKmboxStatus()) : 0;
            if (ui::NavItem(item.label, item.icon, item.label, page_ == item.page, dot)) SetPage(item.page);
        }
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();

    // ---- device bar (bottom, like an account bar)
    {
        const KmboxStatus ks = backgroundManager_->GetKmboxStatus();
        const ImVec2 a(pos.x + 9, pos.y + size.y - kDeviceBarH - 9);
        const ImVec2 b(pos.x + size.x - 9, pos.y + size.y - 9);
        ImGui::SetCursorScreenPos(a);
        const bool clicked = ImGui::InvisibleButton("##device_bar", ImVec2(b.x - a.x, b.y - a.y));
        const bool hovered = ImGui::IsItemHovered();
        if (clicked) SetPage(Page::Devices);
        dl->AddRectFilled(a, b, hovered ? theme::SELECTED : theme::HOVER, 9.0f);

        const ImVec2 c(a.x + 24, (a.y + b.y) * 0.5f);
        dl->AddCircleFilled(c, 15.0f, theme::CONTROL, 24);
        ImFont* bf = fonts.body;
        const ImVec2 is = TextSize(bf, theme::icon::USB);
        dl->AddText(bf, bf->FontSize, ImVec2(c.x - is.x * 0.5f, c.y - is.y * 0.5f - 1), theme::ACCENT, theme::icon::USB);
        dl->AddCircleFilled(ImVec2(c.x + 11, c.y + 10), 5.0f, hovered ? theme::SELECTED : theme::HOVER, 12);
        dl->AddCircleFilled(ImVec2(c.x + 11, c.y + 10), 3.5f, KmboxColor(ks), 12);

        ImFont* sf = fonts.semibold;
        dl->AddText(sf, sf->FontSize, ImVec2(a.x + 47, c.y - 16), theme::TEXT_STRONG, "Kmbox");
        std::string detail = backgroundManager_->GetKmboxStatusString();
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (ks == KmboxStatus::Connected && !kmboxVersion_.empty()) detail = kmboxVersion_;
        }
        ImFont* hf = fonts.header;
        dl->PushClipRect(ImVec2(a.x + 47, a.y), ImVec2(b.x - 22, b.y), true);
        dl->AddText(hf, hf->FontSize, ImVec2(a.x + 47, c.y + 3), theme::TEXT_FAINT, detail.c_str());
        dl->PopClipRect();
        ImFont* cf = fonts.caption;
        const ImVec2 cs = TextSize(cf, theme::icon::CHEVRON_RIGHT);
        dl->AddText(cf, cf->FontSize, ImVec2(b.x - 12 - cs.x, c.y - cs.y * 0.5f), theme::TEXT_MUTED, theme::icon::CHEVRON_RIGHT);
    }
    ImGui::EndChild();
}

void Application::RenderToolbar(ImVec2 pos, ImVec2 size) {
    BeginRegion("##toolbar", pos, size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto& fonts = theme::GetFonts();
    const ImVec2 vo = ImGui::GetMainViewport()->Pos;
    captionRects_.emplace_back(pos.x - vo.x, pos.y - vo.y, pos.x + size.x - vo.x, pos.y + size.y - vo.y);

    const float py = pos.y + (size.y - kPillH) * 0.5f;
    float x = pos.x + 12;

    // ---- left: profile picker on profile pages, page pill elsewhere
    const bool profilePage = page_ == Page::Aim || page_ == Page::Flick || page_ == Page::Recoil;
    if (profilePage) {
        ConfigEditor::ProfileState state;
        if (HasConfig()) {
            state.activeIndex = profileIndex_.load();
            state.appliedCount = static_cast<int>(config_.Access()->profiles.size());
            state.setActive = [this](int index) { SetActiveProfile(index); };
        }
        ImGui::SetCursorScreenPos(ImVec2(x, py));
        ImVec4 r;
        if (configEditor_.RenderProfilePicker(draft_, state, &r)) {
            editPending_ = true;
            lastEdit_ = std::chrono::steady_clock::now();
        }
        AddNoDragRect(ImVec2(r.x, r.y), ImVec2(r.z, r.w));
        x = r.z + 10;
    } else {
        static const char* const kTitles[] = {"Aim", "Magnet", "Recoil", "Detection", "Devices", "Status", "Preview", "ABCurves"};
        static const char* const kIcons[] = {theme::icon::TARGET, theme::icon::LIGHTNING, theme::icon::CHART,
                                             theme::icon::CHIP,   theme::icon::USB,       theme::icon::ACTIVITY,
                                             theme::icon::VIDEO,  theme::icon::CHART};
        const int i = static_cast<int>(page_);
        x = Pill(dl, ImVec2(x, py), kIcons[i], kTitles[i]).x + 10;
    }

    // ---- live status pill
    std::string status;
    bool error = false;
    bool fresh = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        fresh = std::chrono::steady_clock::now() - statusTime_ < std::chrono::seconds(4);
        status = statusText_;
        error = statusError_;
    }
    {
        const char* text = "Live";
        ImU32 dot = theme::OK;
        if (applying_.load() || HasPendingEdits()) {
            text = "Applying\xe2\x80\xa6";
            dot = theme::ACCENT;
        } else if (!HasConfig()) {
            text = "Starting\xe2\x80\xa6";
            dot = theme::TEXT_FAINT;
        } else if (fresh && !error && !status.empty()) {
            text = status.c_str();
        }
        Pill(dl, ImVec2(x, py), nullptr, text, dot, theme::TEXT_MUTED);
    }

    // ---- right: window buttons, error chip
    const float by = pos.y + (size.y - kChromeBtn) * 0.5f;
    float right = pos.x + size.x - 12 - kChromeBtn;
    if (ChromeButton("##close", theme::icon::CHROME_CLOSE, ImVec2(right, by), true)) PostMessageW(g_hWnd, WM_CLOSE, 0, 0);
    AddNoDragRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    right -= kChromeBtn + 2;
    if (ChromeButton("##min", theme::icon::CHROME_MIN, ImVec2(right, by), false)) ShowWindow(g_hWnd, SW_MINIMIZE);
    AddNoDragRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    right -= kChromeBtn + 2;
    if (ChromeButton("##pin", topmost_ ? theme::icon::PIN : theme::icon::UNPIN, ImVec2(right, by), false, topmost_)) {
        topmost_ = !topmost_;
        SetWindowPos(g_hWnd, topmost_ ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(topmost_ ? "Always on top: on" : "Always on top: off");
    AddNoDragRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    right -= kChromeBtn + 2;
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif
    if (ChromeButton("##stealth", stealth_ ? theme::icon::STEALTH_ON : theme::icon::STEALTH_OFF, ImVec2(right, by), false, stealth_)) {
        stealth_ = !stealth_;
        ::SetWindowDisplayAffinity(g_hWnd, stealth_ ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(stealth_ ? "Stealth: hidden from capture" : "Stealth: visible to capture");
    AddNoDragRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());

    if (error && !status.empty()) {
        // Compact warning icon; the message is in the tooltip.
        ImFont* f = fonts.body;
        const ImVec2 is = TextSize(f, theme::icon::WARNING);
        const ImVec2 b(right - 8, py + kPillH);
        const ImVec2 a(b.x - kPillH, py);
        ImGui::SetCursorScreenPos(a);
        ImGui::InvisibleButton("##error_chip", ImVec2(kPillH, kPillH));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(380);
            ImGui::TextUnformatted(status.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        AddNoDragRect(a, b);
        dl->AddRectFilled(a, b, theme::Rgb(0xEF, 0x55, 0x5A, hovered ? 0x40 : 0x26), 7.0f);
        dl->AddText(f, f->FontSize, ImVec2(a.x + (kPillH - is.x) * 0.5f, a.y + (kPillH - is.y) * 0.5f - 1), theme::DANGER,
                    theme::icon::WARNING);
    }
    ImGui::EndChild();
}

void Application::RenderContent(ImVec2 pos, ImVec2 size) {
    BeginRegion("##content", pos, size);

    // Page transition: short fade + rise.
    const float t = std::clamp(
        std::chrono::duration<float>(std::chrono::steady_clock::now() - pageChangedAt_).count() / 0.16f, 0.0f, 1.0f);
    const float ease = 1.0f - (1.0f - t) * (1.0f - t);

    if (page_ == Page::Preview) {
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.2f + 0.8f * ease);
        RenderPreviewPage();
        ImGui::PopStyleVar();
        ImGui::EndChild();
        return;
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(11, 13));
    ImGui::BeginChild("##page", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.2f + 0.8f * ease);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 0));
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (1.0f - ease) * 8.0f);

    bool changed = false;
    switch (page_) {
        case Page::Aim: changed = configEditor_.RenderAim(draft_); break;
        case Page::Flick: changed = configEditor_.RenderFlick(draft_); break;
        case Page::Recoil: changed = configEditor_.RenderRecoil(draft_); break;
        case Page::Detection: changed = configEditor_.RenderDetection(draft_); break;
        case Page::Devices: {
            ConfigEditor::DeviceStatus status;
            const KmboxStatus ks = backgroundManager_->GetKmboxStatus();
            status.state = backgroundManager_->GetKmboxStatusString();
            status.color = KmboxColor(ks);
            status.busy = ks == KmboxStatus::Connecting || applying_.load();
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                if (ks == KmboxStatus::Connected) status.version = kmboxVersion_;
            }
            status.reconnect = [this] {
                reconnectRequested_.store(true);
                editPending_ = true;
                lastEdit_ = std::chrono::steady_clock::now() - kApplyDebounce;
            };
            changed = configEditor_.RenderDevices(draft_, status);
            break;
        }
        case Page::ABCurves: changed = configEditor_.RenderABCurves(draft_); break;
        case Page::Status: overview_.Render(BuildOverviewData()); break;
        default: break;
    }
    if (changed) {
        editPending_ = true;
        lastEdit_ = std::chrono::steady_clock::now();
    }

    ImGui::PopStyleVar(2);
    ImGui::EndChild();
    ImGui::EndChild();
}

void Application::RenderPreviewPage() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(17, 13));
    ImGui::BeginChild("##preview_page", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    ui::Eyebrow("Live preview");
    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::Vec(theme::STAGE));
    ImGui::PushStyleColor(ImGuiCol_Border, theme::Vec(theme::BORDER));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 14));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, theme::CARD_RADIUS);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
    ImGui::BeginChild("##stage", ImVec2(0, -4), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders);
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);

    const capture::CaptureMetrics* captureMetrics = nullptr;
    const detection::DetectionMetrics* detectionMetrics = nullptr;
    if (auto cm = backgroundManager_->GetCaptureManager()) captureMetrics = cm->GetMetrics();
    if (auto de = backgroundManager_->GetDetectionEngine()) detectionMetrics = &de->GetMetrics();

    const auto profile = GetCurrentProfile();
    preview_->Render(frameSlot_, overlaySlot_, backgroundManager_->GetDetectionSlot(), backgroundManager_->GetKeyWatcher(),
                     profile ? &*profile : nullptr, captureMetrics, detectionMetrics);

    ImGui::EndChild();
    ImGui::EndChild();
}

Overview::Data Application::BuildOverviewData() const {
    Overview::Data d;
    if (applying_.load() || HasPendingEdits()) {
        d.configState = "Applying changes\xe2\x80\xa6";
        d.configColor = theme::ACCENT;
    } else if (!HasConfig()) {
        d.configState = "Starting\xe2\x80\xa6";
        d.configColor = theme::TEXT_FAINT;
    } else {
        d.configState = "Live, saved";
        d.configColor = theme::OK;
    }

    const KmboxStatus ks = backgroundManager_->GetKmboxStatus();
    d.kmboxState = backgroundManager_->GetKmboxStatusString();
    d.kmboxColor = KmboxColor(ks);
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (ks == KmboxStatus::Connected) d.kmboxVersion = kmboxVersion_;
    }
    if (auto cm = backgroundManager_->GetCaptureManager()) {
        if (const auto* m = cm->GetMetrics()) {
            d.captureConnected = m->isConnected;
            d.captureFps = m->GetCurrentFPS();
        }
    }
    if (auto de = backgroundManager_->GetDetectionEngine()) {
        const auto& m = de->GetMetrics();
        d.detectionActive = m.isActive;
        d.detectionLatencyMs = m.averageLatencyMs;
    }
    if (HasConfig()) {
        auto cfg = config_.Access();
        d.profileCount = static_cast<int>(cfg->profiles.size());
        d.profileIndex = profileIndex_.load();
        if (d.profileIndex >= 0 && d.profileIndex < d.profileCount) d.profileName = cfg->profiles[d.profileIndex].name;
    }
    d.buttons = GetButtonStates();
    d.keys = GetKeyStates();
    return d;
}
