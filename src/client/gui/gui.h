#pragma once

#include "../modules/module.h"

#include <imgui.h>
#include <string>
#include <vector>

namespace wraith {
namespace theme {
constexpr ImU32 bg = IM_COL32(17, 18, 23, 252);
constexpr ImU32 sidebar = IM_COL32(13, 14, 18, 252);
constexpr ImU32 panel = IM_COL32(24, 25, 32, 255);
constexpr ImU32 panel_hover = IM_COL32(29, 31, 40, 255);
constexpr ImU32 sunken = IM_COL32(19, 20, 26, 255);
constexpr ImU32 raised = IM_COL32(34, 36, 46, 255);
constexpr ImU32 border = IM_COL32(40, 42, 54, 255);
constexpr ImU32 border_hi = IM_COL32(62, 65, 82, 255);

constexpr ImU32 accent = IM_COL32(99, 102, 241, 255);
constexpr ImU32 accent_hover = IM_COL32(118, 121, 248, 255);
constexpr ImU32 accent_soft = IM_COL32(99, 102, 241, 34);
constexpr ImU32 accent_line = IM_COL32(99, 102, 241, 120);
constexpr ImU32 accent_text = IM_COL32(165, 167, 255, 255);

constexpr ImU32 text = IM_COL32(236, 237, 243, 255);
constexpr ImU32 soft = IM_COL32(196, 198, 210, 255);
constexpr ImU32 muted = IM_COL32(140, 143, 160, 255);
constexpr ImU32 dim = IM_COL32(88, 91, 108, 255);
constexpr ImU32 track = IM_COL32(46, 48, 61, 255);

constexpr ImU32 green = IM_COL32(74, 222, 128, 255);
constexpr ImU32 green_soft = IM_COL32(74, 222, 128, 30);
constexpr ImU32 red = IM_COL32(248, 113, 113, 255);
constexpr ImU32 red_fill = IM_COL32(220, 38, 38, 255);
constexpr ImU32 red_soft = IM_COL32(248, 113, 113, 22);

constexpr float win_w = 720.0f;
constexpr float win_h = 480.0f;
constexpr float sidebar_w = 172.0f;
constexpr float header_h = 66.0f;
constexpr float side_item_h = 34.0f;
constexpr float card_h = 58.0f;
constexpr float card_gap = 8.0f;
constexpr float card_pad_x = 16.0f;
constexpr float card_rounding = 9.0f;
constexpr float content_pad = 16.0f;
constexpr float toggle_w = 36.0f;
constexpr float toggle_h = 20.0f;
constexpr float frame_round = 7.0f;
constexpr float window_round = 10.0f;
}

float frame_time();
float animate(float current, float target, float speed);
float ease_out(float progress);
float smooth(float progress);
std::string fit_text(ImFont* font, const std::string& text, float max_width);
ImU32 mix(ImU32 from, ImU32 to, float amount);
ImU32 with_alpha(ImU32 color, float alpha);
ImU32 distance_color(float dist);
ImU32 health_color(float pct);
ImU32 mc_color(char code, ImU32 fallback);

struct Span {
    std::string text;
    ImU32 color;
};

std::vector<Span> parse_spans(const std::string& text, ImU32 fallback);
float spans_width(ImFont* font, float size, const std::vector<Span>& spans);
float draw_spans(ImDrawList* draw_list, ImFont* font, float size, ImVec2 pos, const std::vector<Span>& spans, float alpha);
ImU32 team_color(char code);
void scale_vertices(ImDrawList* draw_list, int start, ImVec2 pivot, float scale);
void put_text(ImDrawList* draw_list, ImFont* font, ImVec2 pos, ImU32 color, const char* text);
void draw_shadow(ImDrawList* draw_list, ImVec2 min, ImVec2 max, float rounding, float shadow_size, float opacity);
void draw_plate(ImDrawList* draw_list, ImVec2 start, ImVec2 end, float rounding, float fade, ImU32 tint);
void draw_category_icon(ImDrawList* draw_list, const std::string& name, ImVec2 center, ImU32 color);

struct PointerLook {
    bool arrow = false;
    float radius = 60.0f;
    float size = 14.0f;
};

void draw_pointer(ImDrawList* draw_list, const PointerLook& look, float angle, ImU32 color, const char* label);

class Gui {
public:
    static Gui& instance();

    void set_visible(bool show);
    void reset();
    void apply_theme();
    void render();

    bool is_visible() const {
        return visible;
    }

    bool should_unload() const {
        return unload_requested;
    }

    bool is_binding() const {
        return binding_module || !binding_profile.empty();
    }

    ImFont* main_font() const {
        return font_main;
    }

    ImFont* bold_font() const {
        return font_bold;
    }

    ImFont* small_font() const {
        return font_small;
    }

    ImFont* nametag_font() const {
        return font_nametag ? font_nametag : font_title;
    }

    ImFont* title_font() const {
        return font_title;
    }

    ImVec2 position() const {
        return window_pos;
    }

    float scale() const {
        return ui_scale;
    }

    void set_position(ImVec2 pos);

private:
    Gui() = default;

    bool visible = false;
    bool unload_requested = false;
    bool clicked = false;
    bool configs_tab = false;
    int selected_category = 0;
    float open_alpha = 0.0f;
    float open_scale = 0.95f;
    float highlight_y = -1.0f;
    float ui_scale = 1.0f;
    float cards_scroll = 0.0f;
    float profiles_scroll = 0.0f;

    char search_text[64] = {};
    char new_profile_name[64] = {};

    Setting* open_dropdown = nullptr;
    const Setting* active_slider = nullptr;
    int active_knob = 1;

    Module* binding_module = nullptr;
    std::string binding_profile;

    bool dragging_window = false;
    bool window_placed = false;
    ImVec2 drag_offset;
    ImVec2 window_pos;

    ImFont* font_title = nullptr;
    ImFont* font_nametag = nullptr;
    ImFont* font_bold = nullptr;
    ImFont* font_main = nullptr;
    ImFont* font_small = nullptr;

    void update_scale();
    void smooth_scroll(float& target);
    bool draw_side_item(ImDrawList* draw_list, const std::string& label, ImVec2 pos, bool active, int enabled_count);
    void draw_module_card(Module* module, float width);
    void draw_setting_row(Setting& setting, float label_x, float right_x, float y);
    void draw_mode_dropdown(Setting& setting, ImVec2 button_min, ImVec2 button_max);
};
}
