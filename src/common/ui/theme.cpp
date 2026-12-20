#include "theme.h"

#include <cstdlib>
#include <filesystem>
#include <string>

namespace theme {
namespace {

Fonts g_fonts;

std::string FontPath(const char* file) {
    std::filesystem::path dir = "C:\\Windows";
    if (const char* windir = std::getenv("WINDIR"); windir && *windir) {
        dir = windir;
    }
    const auto path = dir / "Fonts" / file;
    return std::filesystem::exists(path) ? path.string() : std::string();
}

std::string FirstFont(std::initializer_list<const char*> files) {
    for (const char* f : files) {
        if (auto path = FontPath(f); !path.empty()) return path;
    }
    return {};
}

// Latin-1, general punctuation (· … — ×), arrows.
const ImWchar kTextRanges[] = {0x0020, 0x00FF, 0x2010, 0x2027, 0x2190, 0x2195, 0};
const ImWchar kIconRanges[] = {0xE700, 0xF8FF, 0};

ImFont* AddTextFont(ImFontAtlas* atlas, const std::string& textFile, const std::string& iconFile, float size) {
    ImFont* font = nullptr;
    if (!textFile.empty()) {
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        cfg.PixelSnapH = true;
        font = atlas->AddFontFromFileTTF(textFile.c_str(), size, &cfg, kTextRanges);
    }
    if (!font) {
        ImFontConfig cfg;
        cfg.SizePixels = size;
        font = atlas->AddFontDefault(&cfg);
    }
    if (!iconFile.empty()) {
        ImFontConfig cfg;
        cfg.MergeMode = true;
        cfg.PixelSnapH = true;
        cfg.GlyphOffset = ImVec2(0.0f, size * 0.12f);
        cfg.GlyphMinAdvanceX = size;
        atlas->AddFontFromFileTTF(iconFile.c_str(), size, &cfg, kIconRanges);
    }
    return font;
}

void LoadFonts() {
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    atlas->Clear();

    const std::string regular = FirstFont({"segoeui.ttf"});
    const std::string semibold = FirstFont({"seguisb.ttf", "segoeuib.ttf"});
    const std::string bold = FirstFont({"segoeuib.ttf", "seguisb.ttf"});
    const std::string icons = FirstFont({"SegoeIcons.ttf", "segmdl2.ttf"});

    const std::string& medium = semibold.empty() ? regular : semibold;
    g_fonts.body = AddTextFont(atlas, regular, icons, 14.5f);
    g_fonts.semibold = AddTextFont(atlas, medium, icons, 14.5f);
    g_fonts.strong = AddTextFont(atlas, bold.empty() ? medium : bold, icons, 17.0f);
    g_fonts.caption = AddTextFont(atlas, regular, icons, 13.0f);
    g_fonts.header = AddTextFont(atlas, medium, {}, 10.5f);
    g_fonts.title = AddTextFont(atlas, medium, icons, 20.0f);

    if (!icons.empty()) {
        ImFontConfig cfg;
        cfg.PixelSnapH = true;
        g_fonts.chrome = atlas->AddFontFromFileTTF(icons.c_str(), 11.0f, &cfg, kIconRanges);
    }
    if (!g_fonts.chrome) g_fonts.chrome = g_fonts.caption;

    ImGui::GetIO().FontDefault = g_fonts.body;
}

void ApplyStyleImpl() {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();

    s.WindowPadding = ImVec2(12, 12);
    s.FramePadding = ImVec2(10, 5.5f);  // 13-15 px text -> 26 px fields
    s.ItemSpacing = ImVec2(8, 8);
    s.ItemInnerSpacing = ImVec2(8, 6);
    s.CellPadding = ImVec2(8, 8);
    s.IndentSpacing = 16;
    s.ScrollbarSize = 6;
    s.GrabMinSize = 12;

    s.WindowBorderSize = 0;
    s.ChildBorderSize = 0;
    s.PopupBorderSize = 1;
    s.FrameBorderSize = 0;  // controls are filled, not outlined

    s.WindowRounding = 0;
    s.ChildRounding = 0;
    s.FrameRounding = RADIUS;
    s.PopupRounding = CARD_RADIUS;
    s.ScrollbarRounding = RADIUS;
    s.GrabRounding = RADIUS;
    s.TabRounding = RADIUS;

    s.SelectableTextAlign = ImVec2(0.0f, 0.5f);
    s.WindowMenuButtonPosition = ImGuiDir_None;

    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = Vec(TEXT);
    c[ImGuiCol_TextDisabled] = Vec(TEXT_FAINT);
    c[ImGuiCol_WindowBg] = Vec(PANEL);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = Vec(POPUP);
    c[ImGuiCol_Border] = Vec(BORDER);
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);

    // Fields read as inset wells.
    c[ImGuiCol_FrameBg] = Vec(CONTROL);
    c[ImGuiCol_FrameBgHovered] = Vec(HOVER);
    c[ImGuiCol_FrameBgActive] = Vec(SELECTED);

    c[ImGuiCol_TitleBg] = Vec(BAR);
    c[ImGuiCol_TitleBgActive] = Vec(BAR);
    c[ImGuiCol_TitleBgCollapsed] = Vec(BAR);
    c[ImGuiCol_MenuBarBg] = Vec(BAR);

    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = Vec(BORDER_STRONG);
    c[ImGuiCol_ScrollbarGrabHovered] = Vec(BORDER_HOVER);
    c[ImGuiCol_ScrollbarGrabActive] = Vec(BORDER_HOVER);

    c[ImGuiCol_CheckMark] = Vec(ACCENT);
    c[ImGuiCol_SliderGrab] = Vec(TEXT);
    c[ImGuiCol_SliderGrabActive] = Vec(TEXT_STRONG);

    c[ImGuiCol_Button] = Vec(RAISED);
    c[ImGuiCol_ButtonHovered] = Vec(RAISED_HOVER);
    c[ImGuiCol_ButtonActive] = Vec(RAISED_HOVER);

    c[ImGuiCol_Header] = Vec(SELECTED);
    c[ImGuiCol_HeaderHovered] = Vec(RAISED_HOVER);
    c[ImGuiCol_HeaderActive] = Vec(SELECTED);

    c[ImGuiCol_Separator] = Vec(BORDER);
    c[ImGuiCol_SeparatorHovered] = Vec(BORDER_STRONG);
    c[ImGuiCol_SeparatorActive] = Vec(ACCENT);

    c[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripActive] = ImVec4(0, 0, 0, 0);

    c[ImGuiCol_Tab] = Vec(BAR);
    c[ImGuiCol_TabHovered] = Vec(HOVER);
    c[ImGuiCol_TabSelected] = Vec(PANEL);
    c[ImGuiCol_TabSelectedOverline] = Vec(ACCENT);
    c[ImGuiCol_TabDimmed] = Vec(BAR);
    c[ImGuiCol_TabDimmedSelected] = Vec(PANEL);

    c[ImGuiCol_TableHeaderBg] = Vec(BAR);
    c[ImGuiCol_TableBorderStrong] = Vec(BORDER);
    c[ImGuiCol_TableBorderLight] = Vec(BORDER);
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.02f);

    c[ImGuiCol_TextSelectedBg] = Vec(SELECTED);
    c[ImGuiCol_DragDropTarget] = Vec(ACCENT);
    c[ImGuiCol_NavCursor] = Vec(ACCENT);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.45f);
}

} // namespace

void Apply() {
    LoadFonts();
    ApplyStyleImpl();
}

void ApplyStyle() {
    ApplyStyleImpl();
    if (g_fonts.body) ImGui::GetIO().FontDefault = g_fonts.body;
}

const Fonts& GetFonts() {
    return g_fonts;
}

} // namespace theme
