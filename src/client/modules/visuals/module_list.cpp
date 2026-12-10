#include "../module.h"
#include "../../gui/gui.h"

#include <algorithm>
#include <cfloat>
#include <string>
#include <unordered_map>
#include <vector>

namespace wraith {
namespace {
void render(Module& module_list);

Module create() {
    Module module;
    module.name = "Module List";
    module.category = "Visuals";
    module.description = "Shows enabled modules in a corner of the screen";
    Setting scale = make_slider("Scale", 100.0f, 50.0f, 200.0f, 5.0f);
    scale.suffix = "%";
    Setting background = make_slider("Background", 89.0f, 0.0f, 100.0f, 5.0f);
    background.suffix = "%";
    module.settings.push_back(make_mode("Position", {"Top Right", "Top Left", "Bottom Right", "Bottom Left"}));
    module.settings.push_back(make_mode("Sort", {"Length", "Alphabetical"}));
    module.settings.push_back(scale);
    module.settings.push_back(background);
    module.settings.push_back(make_toggle("Accent Bar", true));
    module.settings.push_back(make_toggle("Show Detail", true));
    module.render = render;

    return module;
}

RegisterModule registration(create);

constexpr float kRowHeight = 22.0f;
constexpr float kPadding = 8.0f;
constexpr float kBarWidth = 3.0f;
constexpr ImU32 kBackground = IM_COL32(11, 12, 16, 255);
constexpr ImU32 kTopColor = IM_COL32(99, 102, 241, 255);
constexpr ImU32 kBottomColor = IM_COL32(168, 85, 247, 255);

struct Row {
    Module* module;
    std::string detail;
    float width;
    float shown;
};

std::unordered_map<std::string, float> slide;

float text_width(ImFont* font, const std::string& text) {
    return font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, text.c_str()).x;
}

std::string detail_of(Module& module) {
    Setting* cps = module.setting("CPS");
    std::string cps_text;

    if(cps) {
        cps_text = std::to_string(static_cast<int>(cps->float_val)) + "-" + std::to_string(static_cast<int>(cps->high_val)) + " CPS";
    }

    for(Setting& setting : module.settings) {
        if(setting.type == SettingType::Mode) {
            return cps ? setting.modes[setting.mode_index] + " " + cps_text : setting.modes[setting.mode_index];
        }
    }

    return cps_text;
}

enum class Corner {
    TopRight,
    TopLeft,
    BottomRight,
    BottomLeft
};

enum class Sort {
    Length,
    Alphabetical
};

struct Layout {
    bool left;
    bool bottom;
    float background;
    bool bar;
};

void sort_rows(std::vector<Row>& rows, Sort sort) {
    std::stable_sort(rows.begin(), rows.end(), [sort](const Row& a, const Row& b) {
        if(sort == Sort::Alphabetical) {
            return a.module->name < b.module->name;
        }

        return a.width > b.width;
    });
}

ImDrawFlags corner_flags(const Layout& layout, bool first) {
    if(first) {
        return layout.left ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersLeft;
    }

    if(layout.bottom) {
        return layout.left ? ImDrawFlags_RoundCornersTopRight : ImDrawFlags_RoundCornersTopLeft;
    }

    return layout.left ? ImDrawFlags_RoundCornersBottomRight : ImDrawFlags_RoundCornersBottomLeft;
}

std::vector<Row> collect_rows(Module& module_list, ImFont* font, ImFont* small_font) {
    bool show_detail = module_list.setting("Show Detail")->bool_val;
    float speed = std::min(12.0f * frame_time(), 1.0f);
    std::vector<Row> rows;

    for(Module& module : ModuleManager::instance().all()) {
        bool hidden = module.bind_only || module.name == "Module List" || module.name == "Notifications";
        bool visible = module_list.enabled && module.enabled && !hidden;
        float& shown = slide[module.name];
        shown += ((visible ? 1.0f : 0.0f) - shown) * speed;

        if(shown < 0.01f) {
            continue;
        }

        std::string detail = show_detail ? detail_of(module) : "";
        float width = text_width(font, module.name) + kPadding * 2.0f;

        if(!detail.empty()) {
            width += 6.0f + text_width(small_font, detail);
        }

        rows.push_back({&module, detail, width, shown});
    }

    return rows;
}

void draw_row(ImDrawList* draw_list, const Row& row, const Layout& layout, size_t idx, size_t count, float x, float y) {
    ImFont* font = Gui::instance().main_font();
    ImFont* small_font = Gui::instance().small_font();
    float top = static_cast<float>(idx) / count;
    float bottom = static_cast<float>(idx + 1) / count;
    ImU32 top_color = with_alpha(mix(kTopColor, kBottomColor, top), row.shown);
    ImU32 bottom_color = with_alpha(mix(kTopColor, kBottomColor, bottom), row.shown);
    ImVec2 min(x, y);
    ImVec2 max(x + row.width, y + kRowHeight);
    float bar_x = layout.left ? min.x : max.x - kBarWidth;

    draw_list->AddRectFilled(min, max, with_alpha(kBackground, row.shown * layout.background), 5.0f, corner_flags(layout, idx == 0));

    if(layout.bar) {
        draw_list->AddRectFilledMultiColor(ImVec2(bar_x, y), ImVec2(bar_x + kBarWidth, max.y), top_color, top_color, bottom_color, bottom_color);
    }

    ImU32 name_color = with_alpha(mix(IM_COL32(176, 179, 255, 255), IM_COL32(220, 172, 255, 255), top), row.shown);
    float name_width = text_width(font, row.module->name);
    draw_list->AddText(font, font->FontSize, ImVec2(x + kPadding, y + (kRowHeight - font->FontSize) * 0.5f), name_color, row.module->name.c_str());

    if(!row.detail.empty()) {
        ImVec2 detail_pos(x + kPadding + name_width + 6.0f, y + (kRowHeight - small_font->FontSize) * 0.5f + 0.5f);
        draw_list->AddText(small_font, small_font->FontSize, detail_pos, with_alpha(IM_COL32(126, 129, 150, 255), row.shown), row.detail.c_str());
    }
}

void render(Module& module_list) {
    ImFont* font = Gui::instance().main_font();
    ImFont* small_font = Gui::instance().small_font();

    if(!font || !small_font) {
        return;
    }

    Corner corner = static_cast<Corner>(module_list.setting("Position")->mode_index);
    Layout layout;
    layout.left = corner == Corner::TopLeft || corner == Corner::BottomLeft;
    layout.bottom = corner == Corner::BottomRight || corner == Corner::BottomLeft;
    layout.background = module_list.setting("Background")->float_val / 100.0f;
    layout.bar = module_list.setting("Accent Bar")->bool_val;
    float scale = module_list.setting("Scale")->float_val / 100.0f;

    std::vector<Row> rows = collect_rows(module_list, font, small_font);
    sort_rows(rows, static_cast<Sort>(module_list.setting("Sort")->mode_index));

    ImDrawList* draw_list = ImGui::GetForegroundDrawList();
    ImVec2 display = ImGui::GetIO().DisplaySize;
    ImVec2 pivot(layout.left ? 0.0f : display.x, layout.bottom ? display.y : 0.0f);
    int start = draw_list->VtxBuffer.Size;
    float y = pivot.y;

    for(size_t i = 0; i < rows.size(); i++) {
        Row& row = rows[i];
        float eased = ease_out(row.shown);
        float hidden = (1.0f - eased) * (row.width + 6.0f);
        float x = layout.left ? -hidden : display.x - row.width + hidden;
        float row_y = layout.bottom ? y - kRowHeight : y;
        draw_row(draw_list, row, layout, i, rows.size(), x, row_y);
        y += (layout.bottom ? -kRowHeight : kRowHeight) * eased;
    }

    scale_vertices(draw_list, start, pivot, scale);
}
}
}
