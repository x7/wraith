#pragma once

#include "../modules/module.h"

#include <imgui.h>
#include <string>
#include <vector>

namespace wraith {
namespace theme {
constexpr ImU32 sidebar = IM_COL32(13, 14, 18, 252);
constexpr ImU32 panel = IM_COL32(24, 25, 32, 255);
constexpr ImU32 border_hi = IM_COL32(62, 65, 82, 255);
constexpr ImU32 accent = IM_COL32(99, 102, 241, 255);
constexpr ImU32 accent_text = IM_COL32(165, 167, 255, 255);
constexpr ImU32 text = IM_COL32(236, 237, 243, 255);
constexpr ImU32 soft = IM_COL32(196, 198, 210, 255);
constexpr ImU32 muted = IM_COL32(140, 143, 160, 255);
constexpr ImU32 dim = IM_COL32(88, 91, 108, 255);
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
void draw_switch(ImDrawList* draw_list, ImVec2 pos, float progress, float hover, float alpha);
void draw_card_frame(ImDrawList* draw_list, ImVec2 min, ImVec2 max, float hover, float lit, float alpha);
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

    void center() {
        window_placed = false;
    }

private:
    Gui() = default;

    bool visible = false;
    bool unload_requested = false;
    bool clicked = false;
    bool right_clicked = false;
    bool profiles_open = false;
    float open_alpha = 0.0f;
    float open_scale = 0.96f;
    float ui_scale = 1.0f;
    float page_scroll = 0.0f;
    float page_anim = 1.0f;
    float highlight = -1.0f;
    int selected_category = 0;

    char search_text[64] = {};
    char new_profile_name[64] = {};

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
    void update_binding();
    void smooth_scroll(float& target);
    void open_page(int category, bool profiles);
    void draw_sidebar(ImVec2 pos, float bottom);
    bool draw_side_item(const std::string& label, ImVec2 pos, float width, bool active, const std::string& count);
    void draw_header(ImVec2 pos, float right);
    float draw_modules(ImVec2 pos, float width);
    float draw_card(Module& module, ImVec2 pos, float width);
    void draw_card_body(Module& module, ImVec2 pos, float width);
    void draw_setting(Setting& setting, ImVec2 pos, float width);
    void draw_modes(Setting& setting, ImVec2 pos, float width);
    float draw_profiles(ImVec2 pos, float width);
    void draw_profile(const std::string& profile, ImVec2 pos, float width);
};
}
