#pragma once

#include "../modules/module.h"

#include <imgui.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace wraith {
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

    ImVec2 position() const {
        return window_pos;
    }

    void set_position(ImVec2 pos) {
        window_pos = pos;
        window_placed = true;
    }

private:
    struct Toast {
        Module* module;
        bool on;
        float age = 0.0f;
        float y = -1.0f;
        float state_anim = 0.0f;
    };

    Gui() = default;

    bool visible = false;
    bool unload_requested = false;
    bool clicked = false;
    bool configs_tab = false;
    int selected_category = 0;
    float open_alpha = 0.0f;
    float open_scale = 0.95f;
    float highlight_y = -1.0f;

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
    ImFont* font_bold = nullptr;
    ImFont* font_main = nullptr;
    ImFont* font_small = nullptr;

    std::vector<Toast> toasts;
    std::unordered_map<Module*, bool> last_state;

    bool draw_side_item(ImDrawList* draw_list, const std::string& label, ImVec2 pos, bool active, int enabled_count);
    void draw_module_card(Module* module, float width);
    void draw_setting_row(Setting& setting, float label_x, float right_x, float y);
    void draw_mode_dropdown(Setting& setting, ImVec2 button_min, ImVec2 button_max);
};
}
