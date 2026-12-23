#include "ConfigEditor.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>

#include <imgui_stdlib.h>

#include "Config/ConfigFile.h"
#include "ObjectDetection/ModelLoader.h"
#include "WindowsHeaders.h"
#include <shellapi.h>
#include "ui/widgets.h"

using namespace config;

namespace {

// Hold / Toggle / Always on, stored as two flags. "Always" means active
// unless the key is held (the key pauses it).
bool Activation(bool& toggleMode, bool& alwaysMode) {
    static const char* const kItems[] = {"Hold", "Toggle", "Always"};
    int index = alwaysMode ? 2 : (toggleMode ? 1 : 0);
    ui::Tip("Hold: active while the key is held.\nToggle: press the key to switch on or off.\nAlways: active all the time; holding the key pauses it.");
    if (!ui::RowSegmented("Activation", &index, kItems, 3)) return false;
    toggleMode = index == 1;
    alwaysMode = index == 2;
    return true;
}

bool FovCard(const char* title, Base& b, int captureSize) {
    bool c = false;
    ui::BeginCard(title);
    ui::FovPreview(captureSize, b.fov.size, b.fov.dynamic.size, b.fov.dynamic.enabled);
    ui::Tip("Targets are picked inside this circle (diameter, in capture pixels).");
    c |= ui::RowSliderInt("Size", &b.fov.size, 8, std::max(64, captureSize), "%d px");
    ui::Tip("Switch to a second FOV size while another button is held.");
    c |= ui::RowToggle("Dynamic FOV", &b.fov.dynamic.enabled);
    if (b.fov.dynamic.enabled) {
        c |= ui::RowKeyBind("Dynamic button", &b.fov.dynamic.key);
        c |= ui::RowSliderInt("Dynamic size", &b.fov.dynamic.size, 8, std::max(64, captureSize), "%d px");
    }
    ui::EndCard();
    return c;
}

bool SmoothingCard(Base& b, float lowest) {
    bool c = false;
    ui::BeginCard("Smoothing");
    ui::RowNotice(theme::icon::INFO, theme::TEXT_FAINT, "Near target  \xe2\x80\x94  far from target", "higher = slower");
    ui::Tip("X smooth: divides horizontal movement each step. The first value is used close to the target, the second at the edge of the FOV.");
    c |= ui::RowRange("X smooth", &b.smooth.x.min, &b.smooth.x.max, lowest, 50.0f, "%.0f");
    ui::Tip("Y smooth: the same for vertical movement. 50 keeps vertical pull very weak.");
    c |= ui::RowRange("Y smooth", &b.smooth.y.min, &b.smooth.y.max, lowest, 50.0f, "%.0f");
    ui::EndCard();
    return c;
}

bool BoosterCard(const char* title, Base& b) {
    bool c = false;
    SmoothBooster& bo = b.smooth.booster;
    ui::BeginCard(title);
    ui::Tip("Multiplies horizontal speed depending on how far the target is.");
    if (ui::RowToggle("Enabled", &bo.enabled)) {
        // Unset values would multiply by zero and stop the aim: start from the usual 1 / 1.5 / 2.
        if (bo.enabled && bo.short_range <= 0.0f) bo.short_range = 1.0f;
        if (bo.enabled && bo.medium <= 0.0f) bo.medium = 1.5f;
        if (bo.enabled && bo.long_range <= 0.0f) bo.long_range = 2.0f;
        c = true;
    }
    ImGui::BeginDisabled(!bo.enabled);
    c |= ui::RowSliderFloat("Short  (< 7 px)", &bo.short_range, 0.1f, 10.0f, "\xc3\x97%.1f");
    c |= ui::RowSliderFloat("Medium  (7\xe2\x80\x93" "13 px)", &bo.medium, 0.1f, 10.0f, "\xc3\x97%.1f");
    c |= ui::RowSliderFloat("Long  (> 13 px)", &bo.long_range, 0.1f, 10.0f, "\xc3\x97%.1f");
    ImGui::EndDisabled();
    ui::EndCard();
    return c;
}

bool AimPointCard(Base& b) {
    bool c = false;
    ui::BeginCard("Aim point");
    ui::Tip("Shifts where on the target the crosshair is pulled to, in capture pixels.");
    c |= ui::OffsetPad("Offset", &b.offset.x, &b.offset.y, 64);
    ui::EndCard();
    return c;
}

bool IsSilentMode(MagnetMode m) {
    return m == MagnetMode::Silent || m == MagnetMode::TrueSilent || m == MagnetMode::RifleXTrueSilent ||
           m == MagnetMode::AssaultRifleXTrueSilent;
}

bool IsAssaultMode(MagnetMode m) {
    return m == MagnetMode::AssaultRifle || m == MagnetMode::AssaultRifleXTrueSilent;
}

} // namespace

void ConfigEditor::Reset() {
    selected_ = 0;
}

Profile& ConfigEditor::Selected(RemoteConfig& draft) {
    if (draft.profiles.empty()) draft.profiles.push_back(DefaultProfile());
    selected_ = std::clamp(selected_, 0, static_cast<int>(draft.profiles.size()) - 1);
    return draft.profiles[selected_];
}

// ============================================================================
// Profile picker (toolbar)
// ============================================================================

bool ConfigEditor::RenderProfilePicker(RemoteConfig& draft, const ProfileState& state, ImVec4* rect) {
    bool changed = draft.profiles.empty();
    Profile& current = Selected(draft);
    auto& profiles = draft.profiles;
    const auto& fonts = theme::GetFonts();

    // ---- pill
    const char* name = current.name.empty() ? "(unnamed)" : current.name.c_str();
    ImFont* f = fonts.semibold;
    const ImVec2 ns = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, name);
    const float h = 32.0f;
    const bool isActive = selected_ == state.activeIndex;
    const float w = ns.x + (isActive ? 96.0f : 82.0f);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##profile_pill", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    if (clicked) ImGui::OpenPopup("##profile_menu");
    const bool open = ImGui::IsPopupOpen("##profile_menu");
    if (rect) *rect = ImVec4(p.x, p.y, p.x + w, p.y + h);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), hovered || open ? theme::HOVER : theme::SIDEBAR, 7.0f);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), theme::BORDER, 7.0f);
    const ImVec2 is = fonts.body->CalcTextSizeA(fonts.body->FontSize, FLT_MAX, 0, theme::icon::PERSON);
    dl->AddText(fonts.body, fonts.body->FontSize, ImVec2(p.x + 14, p.y + (h - is.y) * 0.5f - 1),
                isActive ? theme::ACCENT : theme::TEXT_MUTED, theme::icon::PERSON);
    dl->AddText(f, f->FontSize, ImVec2(p.x + 40, p.y + (h - ns.y) * 0.5f - 1), theme::TEXT_STRONG, name);
    if (isActive) dl->AddCircleFilled(ImVec2(p.x + 40 + ns.x + 10, p.y + h * 0.5f), 3.0f, theme::OK, 12);
    ImFont* cf = fonts.caption;
    const ImVec2 cs = cf->CalcTextSizeA(cf->FontSize, FLT_MAX, 0, theme::icon::CHEVRON_DOWN);
    dl->AddText(cf, cf->FontSize, ImVec2(p.x + w - 14 - cs.x, p.y + (h - cs.y) * 0.5f), theme::TEXT_MUTED,
                theme::icon::CHEVRON_DOWN);

    // ---- menu
    ImGui::SetNextWindowPos(ImVec2(p.x, p.y + h + 16));  // below the (draggable) toolbar
    ImGui::SetNextWindowSize(ImVec2(std::max(w, 250.0f), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 8));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 2));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, theme::Vec(theme::POPUP));
    ImGui::PushStyleColor(ImGuiCol_Border, theme::Vec(theme::BORDER_STRONG));
    if (ImGui::BeginPopup("##profile_menu", ImGuiWindowFlags_NoMove)) {
        ImDrawList* pdl = ImGui::GetWindowDrawList();
        auto menuRow = [&](const char* id, const char* glyph, const char* text, ImU32 color, bool enabled, const char* detail,
                           bool check) {
            const ImVec2 r = ImGui::GetCursorScreenPos();
            const float rw = ImGui::GetContentRegionAvail().x;
            const float rh = 30.0f;
            bool pick = ImGui::InvisibleButton(id, ImVec2(rw, rh));
            const bool hov = enabled && ImGui::IsItemHovered();
            if (!enabled) pick = false;
            if (hov) pdl->AddRectFilled(r, ImVec2(r.x + rw, r.y + rh), theme::HOVER, theme::NAV_RADIUS);
            ImFont* tf = fonts.caption;
            if (glyph) {
                const ImVec2 gs = tf->CalcTextSizeA(tf->FontSize, FLT_MAX, 0, glyph);
                pdl->AddText(tf, tf->FontSize, ImVec2(r.x + 10, r.y + (rh - gs.y) * 0.5f),
                             check ? theme::ACCENT : (enabled ? theme::TEXT_MUTED : theme::TEXT_FAINT), glyph);
            }
            const ImVec2 ts = tf->CalcTextSizeA(tf->FontSize, FLT_MAX, 0, text);
            pdl->AddText(tf, tf->FontSize, ImVec2(r.x + 34, r.y + (rh - ts.y) * 0.5f),
                         !enabled ? theme::TEXT_FAINT : (hov ? theme::ACCENT_HOVER : color), text);
            if (detail && *detail) {
                const ImVec2 ds = tf->CalcTextSizeA(tf->FontSize, FLT_MAX, 0, detail);
                pdl->AddText(tf, tf->FontSize, ImVec2(r.x + rw - 10 - ds.x, r.y + (rh - ds.y) * 0.5f), theme::OK, detail);
            }
            return pick;
        };

        ImGui::PushFont(fonts.caption);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10, 7));
        ImGui::SetNextItemWidth(-FLT_MIN);
        changed |= ImGui::InputTextWithHint("##rename", "Profile name", &current.name);
        ImGui::PopStyleVar();
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 4));

        ui::Eyebrow("Edit profile");
        const int count = static_cast<int>(profiles.size());
        int pickIndex = -1;
        for (int i = 0; i < count; ++i) {
            ImGui::PushID(i);
            const char* pn = profiles[i].name.empty() ? "(unnamed)" : profiles[i].name.c_str();
            if (menuRow("##pick", i == selected_ ? theme::icon::CHECK : nullptr, pn,
                        i == selected_ ? theme::TEXT_STRONG : theme::TEXT, true, i == state.activeIndex ? "active" : nullptr,
                        i == selected_)) {
                pickIndex = i;
            }
            ImGui::PopID();
        }
        if (pickIndex >= 0) {
            selected_ = pickIndex;
            ImGui::CloseCurrentPopup();
        }

        ImGui::Dummy(ImVec2(0, 2));
        const ImVec2 sp = ImGui::GetCursorScreenPos();
        pdl->AddLine(ImVec2(sp.x, sp.y), ImVec2(sp.x + ImGui::GetContentRegionAvail().x, sp.y), theme::BORDER);
        ImGui::Dummy(ImVec2(0, 4));

        const bool canActivate = state.setActive && selected_ != state.activeIndex && selected_ < state.appliedCount;
        if (menuRow("##activate", theme::icon::CHECK, "Set as active profile", theme::TEXT, canActivate, nullptr, false)) {
            state.setActive(selected_);
        }
        if (menuRow("##new", theme::icon::ADD, "New profile", theme::TEXT, true, nullptr, false)) {
            Profile np = DefaultProfile();
            np.name = "Profile " + std::to_string(count + 1);
            profiles.push_back(np);
            selected_ = count;
            changed = true;
        }
        if (menuRow("##dup", theme::icon::COPY, "Duplicate", theme::TEXT, true, nullptr, false)) {
            Profile np = profiles[selected_];
            np.name += " copy";
            profiles.insert(profiles.begin() + selected_ + 1, np);
            ++selected_;
            changed = true;
        }
        if (menuRow("##up", theme::icon::UP, "Move up", theme::TEXT, selected_ > 0, nullptr, false)) {
            std::swap(profiles[selected_], profiles[selected_ - 1]);
            --selected_;
            changed = true;
        }
        if (menuRow("##down", theme::icon::DOWN, "Move down", theme::TEXT, selected_ < count - 1, nullptr, false)) {
            std::swap(profiles[selected_], profiles[selected_ + 1]);
            ++selected_;
            changed = true;
        }
        if (menuRow("##delete", theme::icon::DELETE_, "Delete", theme::DANGER, count > 1, nullptr, false)) {
            profiles.erase(profiles.begin() + selected_);
            selected_ = std::min(selected_, static_cast<int>(profiles.size()) - 1);
            changed = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
    return changed;
}

// ============================================================================
// Aim
// ============================================================================

bool ConfigEditor::RenderAim(RemoteConfig& draft) {
    bool c = false;
    Profile& p = Selected(draft);
    Base& b = p.aim.base;

    ui::BeginColumns("##aim");
    ui::NextColumn();
    ui::BeginCard("Aimbot");
    c |= ui::RowToggle("Enabled", &b.enabled);
    ImGui::BeginDisabled(!b.enabled);
    c |= ui::RowKeyBind("Button", &b.key);
    c |= Activation(p.aim.toggle_mode, p.aim.always_mode);
    ImGui::EndDisabled();
    ui::EndCard();

    ImGui::BeginDisabled(!b.enabled);
    c |= FovCard("Field of view", b, draft.capture.size);
    ImGui::EndDisabled();

    ui::NextColumn();
    ImGui::BeginDisabled(!b.enabled);
    c |= SmoothingCard(b, 1.0f);
    c |= AimPointCard(b);
    c |= BoosterCard("Aim booster", b);
    ImGui::EndDisabled();
    ui::EndColumns();
    return c;
}

// ============================================================================
// Flick
// ============================================================================

bool ConfigEditor::RenderFlick(RemoteConfig& draft) {
    bool c = false;
    Profile& p = Selected(draft);
    Magnet& f = p.flick;

    static const MagnetMode kModes[] = {MagnetMode::AssaultRifle, MagnetMode::Rifle,           MagnetMode::Silent,
                                        MagnetMode::TrueSilent,   MagnetMode::RifleXTrueSilent, MagnetMode::AssaultRifleXTrueSilent};
    static const ui::Tile kTiles[] = {
        {"Assault rifle", "Spray while on target"},
        {"Rifle", "Hold fire or tap fire"},
        {"Silent", "Semi-rage snap shot"},
        {"True silent", "Super rage, instant"},
        {"Rifle \xc3\x97 True silent", "Silent shot, then rifle"},
        {"Assault \xc3\x97 True silent", "Silent shot, then spray"},
    };
    int modeIndex = 0;
    for (int i = 0; i < 6; ++i) {
        if (kModes[i] == f.mode) modeIndex = i;
    }
    const bool silent = IsSilentMode(f.mode);
    const bool assault = IsAssaultMode(f.mode);

    ui::BeginColumns("##flick");
    ui::NextColumn();
    ui::BeginCard("Magnet");
    c |= ui::RowToggle("Enabled", &f.base.enabled);
    ImGui::BeginDisabled(!f.base.enabled);
    c |= ui::RowKeyBind("Button", &f.base.key);
    c |= Activation(f.toggle_mode, f.always_mode);
    ui::Tip("The part of the target the crosshair must be on before firing.");
    c |= ui::RowEnumSegmented("Trigger zone", &f.zone, {
        {MagnetZone::Head, "Head"},
        {MagnetZone::Body, "Body"},
        {MagnetZone::Full, "Full"},
    });
    ImGui::EndDisabled();
    ui::EndCard();

    ImGui::BeginDisabled(!f.base.enabled);
    ui::BeginCard("Mode");
    if (ui::Tiles("##modes", &modeIndex, kTiles, 6, 2)) {
        f.mode = kModes[modeIndex];
        c = true;
    }
    ui::EndCard();
    ImGui::EndDisabled();

    ui::NextColumn();
    ImGui::BeginDisabled(!f.base.enabled);
    ui::BeginCard("Timing");
    if (silent) {
        ui::Tip("How long the silent click holds the trigger.");
        c |= ui::RowSliderInt("Click hold", &f.cooldown, 0, 500, "%d ms");
        ui::Tip("Pause after a silent shot before anything else happens.");
        c |= ui::RowSliderInt("Pause after shot", &f.delay, 0, 1000, "%d ms");
    } else {
        ui::Tip("Time on target before firing starts.");
        c |= ui::RowSliderInt("Fire delay", &f.delay, 0, 1000, "%d ms");
        if (assault) {
            ui::Tip("Keep firing this long after losing the target.");
            c |= ui::RowSliderInt("Release after", &f.cooldown, 0, 2000, "%d ms");
        } else {
            ui::Tip("How long each tap holds fire (at least 90 ms).");
            c |= ui::RowSliderInt("Tap length", &f.cooldown, 0, 2000, "%d ms");
        }
    }
    ui::Tip("Rest after a shot before the next flick can start.");
    c |= ui::RowSliderInt("Rest between", &f.sleep, 0, 2000, "%d ms");
    if (assault && f.always_mode) {
        ui::Tip("Always mode: stop the spray after this long.");
        c |= ui::RowSliderInt("Burst length", &f.duration, 0, 5000, "%d ms");
    }
    ui::EndCard();

    if (silent) {
        ui::BeginCard("Silent shot");
        ui::Tip("Match this to your in-game sensitivity; converts the snap distance into mouse movement.");
        c |= ui::RowDouble("In-game sensitivity", &f.sensitivity, 0.1, 10.0, "%.2f", 0.01f);
        ui::Tip("Move the crosshair back to where it was after the shot.");
        c |= ui::RowToggle("Snap back", &f.gay);
        ui::EndCard();
    }

    c |= FovCard("Field of view", f.base, draft.capture.size);
    if (f.mode != MagnetMode::TrueSilent) {
        c |= SmoothingCard(f.base, 0.0f);
        c |= BoosterCard("Magnet booster", f.base);
    }
    c |= AimPointCard(f.base);
    ImGui::EndDisabled();
    ui::EndColumns();
    return c;
}

// ============================================================================
// Recoil
// ============================================================================

bool ConfigEditor::RenderRecoil(RemoteConfig& draft) {
    bool c = false;
    Profile& p = Selected(draft);
    Recoil& r = p.recoil;

    ui::BeginColumns("##recoil_top");
    ui::NextColumn();
    ui::BeginCard("Recoil control");
    c |= ui::RowToggle("Enabled", &r.enabled);
    ImGui::BeginDisabled(!r.enabled);
    ui::Tip("Delay before compensation starts.");
    c |= ui::RowSliderInt("Start delay", &r.delay, 0, 1000, "%d ms");
    ui::Tip("Time per level of the pattern.");
    c |= ui::RowSliderInt("Time per level", &r.duration, 1, 500, "%d ms");
    ui::Tip("Higher values = more recoil compensation. 50\xe2\x80\x93" "70% recommended.");
    c |= ui::RowSliderInt("Reduction factor", &r.factor, 0, 100, "%d%%");
    ImGui::EndDisabled();
    ui::EndCard();

    ui::NextColumn();
    ui::BeginCard("How it works");
    ui::RowNotice(theme::icon::TARGET, theme::ACCENT, "Active while firing with aimbot or magnet engaged");
    ui::RowNotice(theme::icon::CHART, theme::ACCENT, "Each level pulls down: value \xc3\x97 reduction factor");
    char buf[96];
    snprintf(buf, sizeof(buf), "A new level every %d ms after a %d ms delay", std::max(1, r.duration), r.delay);
    ui::RowNotice(theme::icon::ACTIVITY, theme::ACCENT, buf);
    snprintf(buf, sizeof(buf), "Total %d ms", r.delay + std::max(1, r.duration) * static_cast<int>(r.pattern.size()));
    ui::RowNotice(theme::icon::REFRESH, theme::ACCENT, "The last level repeats until you stop firing", buf);
    ui::EndCard();
    ui::EndColumns();

    ImGui::BeginDisabled(!r.enabled);
    ui::BeginCard("Recoil pattern");
    ImGui::Dummy(ImVec2(0, 8));
    c |= ui::PatternEditor("##pattern", &r.pattern, std::max(1, r.duration));
    ui::EndCard();
    ImGui::EndDisabled();
    return c;
}

// ============================================================================
// Detection
// ============================================================================

namespace {

using ObjectDetection::ModelInfo;
using Format = ObjectDetection::ModelLoader::ModelFormat;

enum Role { RoleOff, RoleHead, RoleBody, RoleAbility, RoleFlash };

Backend BackendFor(Format f) {
    switch (f) {
        case Format::OPENVINO: return Backend::OpenVINO;
        case Format::TENSORRT: return Backend::TensorRT;
        case Format::ONNX:
        default: return Backend::ONNX;
    }
}

std::string LowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// What a class name most likely means.
Role GuessRole(const std::string& rawName) {
    const std::string n = LowerCopy(rawName);
    auto has = [&](const char* s) { return n.find(s) != std::string::npos; };
    if (has("flash")) return RoleFlash;
    if (has("abil") || has("skill")) return RoleAbility;
    if (has("dead") || has("team") || n == "tm" || has("ally") || has("friend") || has("weapon")) return RoleOff;
    if (has("head") || n == "h" || n == "ch" || n == "th" || n == "cth" || n == "tth") return RoleHead;
    if (has("body") || has("player") || has("person") || has("enemy") || has("human") || n == "c" || n == "t" ||
        n == "ct" || n == "character")
        return RoleBody;
    return RoleOff;
}

// Roles for every class: from the names when they say something, otherwise
// body / head alternating (the usual layout of 2- and 4-class models).
std::vector<Role> SuggestRoles(const std::vector<std::string>& names, int count) {
    std::vector<Role> roles(count, RoleOff);
    bool any = false;
    for (int i = 0; i < count && i < static_cast<int>(names.size()); ++i) {
        roles[i] = GuessRole(names[i]);
        any |= roles[i] == RoleHead || roles[i] == RoleBody;
    }
    if (!any && count % 2 == 0) {
        for (int i = 0; i < count; ++i) roles[i] = (i % 2 == 0) ? RoleBody : RoleHead;
    }
    return roles;
}

std::vector<Role> RolesFromModel(const CustomModel& cm, int count) {
    std::vector<Role> roles(count, RoleOff);
    auto mark = [&](const std::vector<int32_t>& ids, Role r) {
        for (int32_t id : ids) {
            if (id >= 0 && id < count) roles[id] = r;
        }
    };
    mark(cm.body_ids, RoleBody);
    mark(cm.head_ids, RoleHead);
    mark(cm.ability_ids, RoleAbility);
    mark(cm.flash_ids, RoleFlash);
    return roles;
}

void StoreRoles(CustomModel& cm, const std::vector<Role>& roles) {
    cm.head_ids.clear();
    cm.body_ids.clear();
    cm.ability_ids.clear();
    cm.flash_ids.clear();
    for (int i = 0; i < static_cast<int>(roles.size()); ++i) {
        switch (roles[i]) {
            case RoleHead: cm.head_ids.push_back(i); break;
            case RoleBody: cm.body_ids.push_back(i); break;
            case RoleAbility: cm.ability_ids.push_back(i); break;
            case RoleFlash: cm.flash_ids.push_back(i); break;
            default: break;
        }
    }
    if (!cm.head_ids.empty()) cm.head.id = cm.head_ids.front();
    if (!cm.body_ids.empty()) cm.body.id = cm.body_ids.front();
}

std::string SizeText(uintmax_t bytes) {
    char buf[32];
    if (bytes >= 1024 * 1024) snprintf(buf, sizeof(buf), "%.1f MB", bytes / (1024.0 * 1024.0));
    else snprintf(buf, sizeof(buf), "%.0f KB", bytes / 1024.0);
    return buf;
}

// One-line summary under a model's name: "YOLO11n · 256 px · 5 classes"
std::string ModelSubtitle(const ModelInfo& m) {
    std::string s;
    auto add = [&](const std::string& part) {
        if (part.empty()) return;
        if (!s.empty()) s += "  \xc2\xb7  ";
        s += part;
    };
    add(m.architecture);
    if (m.imageSize > 0) add(std::to_string(m.imageSize) + " px");
    if (!m.classes.empty()) add(std::to_string(m.classes.size()) + (m.classes.size() == 1 ? " class" : " classes"));
    if (s.empty()) s = "No metadata";
    return s;
}

} // namespace

void ConfigEditor::RefreshModels(bool force) {
    const auto now = std::chrono::steady_clock::now();
    if (!force && scannedAt_ != std::chrono::steady_clock::time_point{} && now - scannedAt_ < std::chrono::seconds(3)) return;
    scannedAt_ = now;
    models_ = ObjectDetection::ModelCatalog::Scan();
}

const ModelInfo* ConfigEditor::SelectedModel(const Model& model) const {
    if (model.custom.path.empty()) return nullptr;
    const std::string want = LowerCopy(model.custom.path);
    const Format format = model.backend == Backend::TensorRT   ? Format::TENSORRT
                          : model.backend == Backend::OpenVINO ? Format::OPENVINO
                                                               : Format::ONNX;
    const ModelInfo* byName = nullptr;
    for (const ModelInfo& m : models_) {
        if (m.format != format) continue;
        if (LowerCopy(m.id) == want) return &m;
        // The loader also accepts the bare file name from any sub-folder
        if (!byName && LowerCopy(ObjectDetection::ModelLoader::ToUtf8(m.file.stem())) == LowerCopy(ObjectDetection::ModelLoader::ToUtf8(ObjectDetection::ModelLoader::FromUtf8(want).filename()))) byName = &m;
    }
    return byName;
}

bool ConfigEditor::ModelListCard(Model& model) {
    bool c = false;
    ui::BeginCard("Models");
    static const char* const kFilters[] = {"All", "ONNX", "OpenVINO", "TensorRT"};
    ui::Tip("Model files found in the models folder next to the app (and its sub-folders).");
    ui::RowSegmented("Show", &formatFilter_, kFilters, 4, 250.0f);

    std::vector<const ModelInfo*> shown;
    for (const ModelInfo& m : models_) {
        if (formatFilter_ == 1 && m.format != Format::ONNX) continue;
        if (formatFilter_ == 2 && m.format != Format::OPENVINO) continue;
        if (formatFilter_ == 3 && m.format != Format::TENSORRT) continue;
        shown.push_back(&m);
    }

    if (shown.empty()) {
        ui::RowNotice(theme::icon::WARNING, theme::WARN, models_.empty() ? "No models found" : "None in this format",
                      "models\\ next to the app");
    } else {
        const ModelInfo* current = SelectedModel(model);
        const auto& fonts = theme::GetFonts();
        const float rowH = 46.0f;
        const float listH = std::min<float>(static_cast<float>(shown.size()), 6.5f) * rowH + 4.0f;
        ImGui::Dummy(ImVec2(0, 6));
        ImGui::BeginChild("##model_list", ImVec2(0, listH), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float w = ImGui::GetContentRegionAvail().x;
        for (size_t i = 0; i < shown.size(); ++i) {
            const ModelInfo& m = *shown[i];
            ImGui::PushID(static_cast<int>(i));
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool clicked = ImGui::InvisibleButton("##model", ImVec2(w, rowH - 4));
            const bool hovered = ImGui::IsItemHovered();
            const bool sel = &m == current;
            if (hovered && !m.description.empty()) ImGui::SetTooltip("%s\n%s", m.description.c_str(), ObjectDetection::ModelLoader::ToUtf8(m.file).c_str());
            else if (hovered) ImGui::SetTooltip("%s", ObjectDetection::ModelLoader::ToUtf8(m.file).c_str());
            ImGui::PopID();

            const ImVec2 b(p.x + w, p.y + rowH - 4);
            dl->AddRectFilled(p, b, ImGui::GetColorU32(sel ? theme::ACCENT_SOFT : (hovered ? theme::HOVER : theme::CONTROL)), 8.0f);
            if (sel) dl->AddRect(p, b, ImGui::GetColorU32(theme::ACCENT), 8.0f, 0, 1.4f);

            // format + precision tags on the right
            const char* fmtName = ObjectDetection::ModelCatalog::FormatName(m.format);
            ImFont* cf = fonts.caption;
            float right = b.x - 10;
            auto tag = [&](const char* text, ImU32 color) {
                const ImVec2 ts = cf->CalcTextSizeA(cf->FontSize, FLT_MAX, 0, text);
                const ImVec2 ta(right - ts.x - 14, p.y + (rowH - 4 - 20) * 0.5f);
                dl->AddRectFilled(ta, ImVec2(right, ta.y + 20), ImGui::GetColorU32(theme::RAISED), 5.0f);
                dl->AddText(cf, cf->FontSize, ImVec2(ta.x + 7, ta.y + (20 - ts.y) * 0.5f), ImGui::GetColorU32(color), text);
                right = ta.x - 5;
            };
            tag(fmtName, sel ? theme::ACCENT_HOVER : theme::TEXT_MUTED);
            if (!m.precision.empty()) tag(m.precision.c_str(), theme::TEXT_MUTED);

            dl->PushClipRect(p, ImVec2(right - 4, b.y), true);
            const std::string title = ObjectDetection::ModelLoader::ToUtf8(m.file.stem());
            dl->AddText(fonts.semibold, fonts.semibold->FontSize, ImVec2(p.x + 12, p.y + 5),
                        ImGui::GetColorU32(sel ? theme::TEXT_STRONG : theme::TEXT), title.c_str());
            const std::string sub = ModelSubtitle(m);
            dl->AddText(cf, cf->FontSize, ImVec2(p.x + 12, p.y + 24), ImGui::GetColorU32(theme::TEXT_FAINT), sub.c_str());
            dl->PopClipRect();

            if (clicked && !sel) {
                model.name = ModelName::CustomModel;
                model.custom.path = m.id;
                model.backend = BackendFor(m.format);
                if (m.format == Format::TENSORRT) model.device = Device::GPU;
                if (m.precision == "INT8") model.mode = Compute::INT8;
                else if (m.precision == "FP16") model.mode = Compute::FP16;
                const int count = m.classes.empty() ? std::max(2, unknownClassCount_) : static_cast<int>(m.classes.size());
                if (!m.classes.empty()) StoreRoles(model.custom, SuggestRoles(m.classes, count));
                else if (model.custom.head_ids.empty() && model.custom.body_ids.empty()) StoreRoles(model.custom, SuggestRoles({}, count));
                c = true;
            }
            ImGui::Dummy(ImVec2(0, 0));
        }
        ImGui::EndChild();
        ImGui::Dummy(ImVec2(0, 4));
    }

    std::string where;
    for (const auto& dir : ObjectDetection::ModelLoader::SearchDirs()) {
        std::error_code ec;
        where += "\n" + ObjectDetection::ModelLoader::ToUtf8(std::filesystem::absolute(dir, ec));
    }
    ui::Tip(("Searched folders:" + where).c_str());
    char count[48];
    snprintf(count, sizeof(count), "%zu found", models_.size());
    if (ui::RowButton(count, "Rescan")) RefreshModels(true);
    const std::filesystem::path appModels = ObjectDetection::ModelLoader::AppModelsDir();
    ui::Tip(("Put .onnx, .engine or .xml + .bin files here (sub-folders are fine):\n" + ObjectDetection::ModelLoader::ToUtf8(appModels)).c_str());
    if (ui::RowButton("Models folder", "Open folder")) {
        ::ShellExecuteW(nullptr, L"open", appModels.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        RefreshModels(true);
    }
    ui::EndCard();
    return c;
}

bool ConfigEditor::ModelInfoCard(Model& model, const ModelInfo* info) {
    bool c = false;
    ui::BeginCard("Selected model");
    if (!info) {
        if (model.custom.path.empty()) {
            ui::RowNotice(theme::icon::INFO, theme::TEXT_MUTED, "Pick a model from the list");
        } else {
            const char* ext = model.backend == Backend::TensorRT ? ".engine" : model.backend == Backend::OpenVINO ? ".xml" : ".onnx";
            ui::RowNotice(theme::icon::WARNING, theme::DANGER, (model.custom.path + ext).c_str(), "not found");
        }
        ui::EndCard();
        return c;
    }

    ui::RowValue("Name", ObjectDetection::ModelLoader::ToUtf8(info->file.stem()).c_str(), theme::TEXT_STRONG);
    if (!info->architecture.empty()) ui::RowValue("Architecture", info->architecture.c_str());
    if (!info->dataset.empty()) ui::RowValue("Trained on", info->dataset.c_str());
    char buf[96];
    if (info->imageSize > 0) {
        snprintf(buf, sizeof(buf), "%d \xc3\x97 %d px", info->imageSize, info->imageSize);
        ui::RowValue("Input", buf);
    }
    snprintf(buf, sizeof(buf), "%s%s%s  \xc2\xb7  %s", ObjectDetection::ModelCatalog::FormatName(info->format),
             info->precision.empty() ? "" : " ", info->precision.c_str(), SizeText(info->bytes).c_str());
    ui::RowValue("File", buf);
    if (info->format != Format::TENSORRT) {
        ui::Tip("Processing unit for inference.");
        c |= ui::RowEnumSegmented("Device", &model.device, {{Device::GPU, "GPU"}, {Device::CPU, "CPU"}, {Device::NPU, "NPU"}});
    }
    ui::EndCard();
    return c;
}

bool ConfigEditor::ClassesCard(Model& model, const ModelInfo* info) {
    bool c = false;
    CustomModel& cm = model.custom;
    const bool named = info && !info->classes.empty();
    int count = named ? static_cast<int>(info->classes.size()) : unknownClassCount_;
    if (!named) {
        // Show at least every class that already has a role
        for (const auto* ids : {&cm.head_ids, &cm.body_ids, &cm.ability_ids, &cm.flash_ids}) {
            for (int32_t id : *ids) count = std::max(count, id + 1);
        }
        unknownClassCount_ = count;
    }

    ui::BeginCard("Classes");
    if (!named) {
        ui::RowNotice(theme::icon::INFO, theme::TEXT_FAINT, "Class names aren't stored in this file", "set the roles by id");
        ui::Tip("How many classes the model detects.");
        if (ui::RowInt("Class count", &unknownClassCount_, 1, 64)) count = unknownClassCount_;
    } else {
        ui::RowNotice(theme::icon::INFO, theme::TEXT_FAINT, "What each class is", info->classesFrom.c_str());
    }

    std::vector<Role> roles = RolesFromModel(cm, count);
    static const char* const kRoles[] = {"Off", "Head", "Body", "Skill", "Flash"};

    bool rolesChanged = false;
    for (int i = 0; i < count; ++i) {
        char label[96];
        const char* name = named ? info->classes[i].c_str() : "class";
        snprintf(label, sizeof(label), "%d  %s", i, named ? name : "");
        int r = roles[i];
        if (i == 0) ui::Tip("Head / Body: aimed at.\nSkill: an ability, uses the ability confidence.\nFlash: dodged.\nOff: ignored.");
        if (ui::RowSegmented(label, &r, kRoles, 5, 215.0f)) {
            roles[i] = static_cast<Role>(r);
            rolesChanged = true;
        }
    }
    if (ui::RowButton("Suggested roles", "Apply", named)) {
        roles = SuggestRoles(info->classes, count);
        rolesChanged = true;
    }
    if (rolesChanged) {
        StoreRoles(cm, roles);
        c = true;
    }
    if (cm.head_ids.empty() && cm.body_ids.empty()) {
        ui::RowNotice(theme::icon::WARNING, theme::WARN, "No head or body class: nothing to aim at");
    }
    ui::EndCard();
    return c;
}

bool ConfigEditor::RenderDetection(RemoteConfig& draft) {
    bool c = false;
    Mode& mode = draft.mode;
    Model& m = mode.model;
    if (m.name != ModelName::CustomModel) {
        NormalizeModel(m);
        c = true;
    }
    const bool objectDetection = mode.type == DetectionMode::ObjectDetection;
    if (objectDetection) RefreshModels(false);
    const ModelInfo* info = objectDetection ? SelectedModel(m) : nullptr;

    ui::BeginColumns("##detection");
    ui::NextColumn();
    ui::BeginCard("Detection engine");
    {
        static const ui::Tile kMethods[] = {
            {"Pixel seek", "Fast pixel-based detection"},
            {"Object detection", "AI-powered recognition"},
        };
        int method = objectDetection ? 1 : 0;
        if (ui::Tiles("##method", &method, kMethods, 2, 2)) {
            mode.type = method == 0 ? DetectionMode::PixelSeek : DetectionMode::ObjectDetection;
            c = true;
        }
    }
    if (!objectDetection) {
        ui::Tip("Target color scheme: the outline color of enemies in the game.");
        c |= ui::RowEnumSegmented("Color profile", &mode.color_profile, {
            {ColorProfile::Red, "Red"},
            {ColorProfile::Yellow, "Yellow"},
            {ColorProfile::Purple, "Purple"},
        });
    }
    ui::EndCard();
    if (objectDetection) c |= ModelListCard(m);

    ui::NextColumn();
    if (objectDetection) {
        c |= ModelInfoCard(m, info);
        c |= ClassesCard(m, info);

        ui::BeginCard("Confidence");
        ui::Tip("Detections scoring below this are ignored.");
        c |= ui::RowPercent("Min confidence", &m.min_confidence);
        if (!m.custom.ability_ids.empty()) {
            ui::Tip("Threshold for ability classes. Never below the min confidence.");
            c |= ui::RowPercent("Min ability confidence", &m.ability_min_confidence);
        }
        if (m.ability_min_confidence < m.min_confidence) {
            m.ability_min_confidence = m.min_confidence;
            c = true;
        }
        if (m.flash_min_confidence < m.min_confidence) {
            m.flash_min_confidence = m.min_confidence;
            c = true;
        }
        ui::EndCard();

        if (!m.custom.flash_ids.empty()) {
            ui::BeginCard("Flash dodge");
            ui::Tip("Turns away from a detected flash. Never below the min confidence.");
            c |= ui::RowPercent("Min flash confidence", &m.flash_min_confidence);
            ui::Tip("Your in-game mouse sensitivity setting.");
            c |= ui::RowSliderFloat("In-game sensitivity", &m.in_game_sensitivity, 0.1f, 10.0f, "%.2f");
            ui::EndCard();
        }
    }
    ui::EndColumns();
    return c;
}

// ============================================================================
// Devices (capture + kmbox)
// ============================================================================

bool ConfigEditor::CaptureCards(RemoteConfig& draft) {
    bool c = false;
    Capture& cap = draft.capture;

    ui::BeginCard("Capture");
    c |= ui::RowEnum("Source", &cap.mode, {
        {CaptureMode::DXGI, "This PC (DXGI)"},
        {CaptureMode::WGC, "This PC (WGC)"},
        {CaptureMode::CaptureCard, "Capture card"},
        {CaptureMode::NDI, "NDI"},
        {CaptureMode::UDP, "Network stream"},
        {CaptureMode::Teleport, "Teleport"},
    });
    ui::Tip("Square region around the screen centre that is analysed. Larger costs more time per frame.");
    c |= ui::RowSliderInt("Area", &cap.size, 64, 1024, "%d px");
    {
        // Screen thumbnail with the capture square in the middle
        const float h = 74.0f;
        const float monW = static_cast<float>(std::max(1, draft.monitor.width));
        const float monH = static_cast<float>(std::max(1, draft.monitor.height));
        const float w = h * monW / monH;
        const ImVec2 a = ui::RowBegin("Coverage", w, h, h + 16);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(a, ImVec2(a.x + w, a.y + h), ImGui::GetColorU32(theme::STAGE), theme::RADIUS);
        dl->AddRect(a, ImVec2(a.x + w, a.y + h), ImGui::GetColorU32(theme::BORDER_STRONG), theme::RADIUS);
        const float s = std::min(h, cap.size * h / monH);
        const ImVec2 cc(a.x + w * 0.5f, a.y + h * 0.5f);
        dl->AddRectFilled(ImVec2(cc.x - s * 0.5f, cc.y - s * 0.5f), ImVec2(cc.x + s * 0.5f, cc.y + s * 0.5f),
                          ImGui::GetColorU32(theme::ACCENT_SOFT));
        dl->AddRect(ImVec2(cc.x - s * 0.5f, cc.y - s * 0.5f), ImVec2(cc.x + s * 0.5f, cc.y + s * 0.5f),
                    ImGui::GetColorU32(theme::ACCENT));
        ui::RowEnd();
    }
    switch (cap.mode) {
        case CaptureMode::CaptureCard:
            c |= ui::RowIntPair("Card resolution", "W", &cap.capture_card.width, "H", &cap.capture_card.height, 320, 7680);
            c |= ui::RowEnumSegmented("Color format", &cap.capture_card.color_format, {
                {CaptureCardColorFormat::NV12, "NV12"},
                {CaptureCardColorFormat::MJPEG, "MJPEG"},
            });
            break;
        case CaptureMode::UDP:
            c |= ui::RowText("Stream address", &cap.udp.uri, "udp://0.0.0.0:5000", 170.0f);
            c |= ui::RowIntPair("Offset", "X", &cap.udp.offset_x, "Y", &cap.udp.offset_y, 0, 4096);
            break;
        case CaptureMode::NDI:
            c |= ui::RowIntPair("Offset", "X", &cap.ndi.offset_x, "Y", &cap.ndi.offset_y, 0, 4096);
            break;
        case CaptureMode::Teleport:
            ui::Tip("Only connect to this sender. Leave empty to use the first one found.");
            c |= ui::RowText("Sender IP", &cap.teleport.host, "any", 150.0f);
            c |= ui::RowIntPair("Offset", "X", &cap.teleport.offset_x, "Y", &cap.teleport.offset_y, 0, 4096);
            break;
        case CaptureMode::WGC:
            ui::Tip("Requires Windows 11 build 22000+. Removes the yellow capture border.");
            c |= ui::RowToggle("Hide border", &cap.wgc.disable_border);
            break;
        default:
            break;
    }
    ui::EndCard();

    ui::BeginCard("Monitor");
    ui::Tip("Resolution of the screen the game runs on (used to scale mouse movement).");
    c |= ui::RowIntPair("Resolution", "W", &draft.monitor.width, "H", &draft.monitor.height, 320, 7680);
    char detected[64];
    snprintf(detected, sizeof(detected), "Use %d \xc3\x97 %d", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    ui::Tip("Detected screen resolution of this PC.");
    if (ui::RowButton("Detected", detected)) {
        draft.monitor.width = GetSystemMetrics(SM_CXSCREEN);
        draft.monitor.height = GetSystemMetrics(SM_CYSCREEN);
        c = true;
    }
    ui::EndCard();
    return c;
}

bool ConfigEditor::DeviceCards(RemoteConfig& draft, const DeviceStatus& status) {
    bool c = false;
    Commander& cmd = draft.commander;

    ui::BeginCard("Commander");
    ui::RowValue("Status", status.state.c_str(), theme::TEXT, status.color);
    ui::RowValue("Device", status.version.empty() ? "-" : status.version.c_str());
    ui::Tip("Changing the connection below reconnects automatically.");
    if (ui::RowButton("Connection", status.busy ? "Connecting\xe2\x80\xa6" : "Reconnect",
                      !status.busy && static_cast<bool>(status.reconnect))) {
        status.reconnect();
    }
    ui::EndCard();

    ui::BeginCard("Connection");
    c |= ui::RowEnumSegmented("Type", &cmd.mode, {{CommanderMode::COM, "USB serial"}, {CommanderMode::NET, "Network"}, {CommanderMode::Medius, "Medius"}});
    if (cmd.mode == CommanderMode::NET) {
        c |= ui::RowText("IP address", &cmd.ip, "192.168.2.188", 150.0f);
        c |= ui::RowInt("Port", &cmd.port, 1, 65535);
        ui::Tip("Shown on the device's screen.");
        c |= ui::RowText("UUID", &cmd.uuid, "device UUID", 150.0f);
    } else if (cmd.mode == CommanderMode::Medius) {
        ui::RowNotice(theme::icon::INFO, theme::TEXT_FAINT, "Medius device is auto-detected via USB");
    } else {
        ui::RowNotice(theme::icon::INFO, theme::TEXT_FAINT, "The USB device is found automatically");
    }
    ui::Tip("Disable mask: the buttons bound to aim or magnet are normally hidden from the game. Turn on to let them through.");
    c |= ui::RowToggle("Disable mask", &cmd.no_mask);
    ui::EndCard();
    return c;
}

bool ConfigEditor::RenderDevices(RemoteConfig& draft, const DeviceStatus& status) {
    bool c = false;
    ui::BeginColumns("##devices");
    ui::NextColumn();
    c |= CaptureCards(draft);
    ui::NextColumn();
    c |= DeviceCards(draft, status);
    ui::EndColumns();
    return c;
}
