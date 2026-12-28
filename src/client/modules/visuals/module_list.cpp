#include "../module.h"
#include "../../gui/gui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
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

constexpr float kRowHeight = 23.0f;
constexpr float kPadding = 10.0f;
constexpr float kDetailGap = 6.0f;
constexpr float kBarWidth = 3.0f;
constexpr float kRound = 7.0f;
constexpr ImU32 kBackground = IM_COL32(17, 18, 24, 255);
constexpr ImU32 kOutline = IM_COL32(58, 58, 84, 255);
constexpr ImU32 kDetail = IM_COL32(160, 163, 184, 255);
constexpr ImU32 kTopColor = IM_COL32(99, 102, 241, 255);
constexpr ImU32 kBottomColor = IM_COL32(168, 85, 247, 255);
constexpr ImU32 kTopName = IM_COL32(186, 189, 255, 255);
constexpr ImU32 kBottomName = IM_COL32(222, 178, 255, 255);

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

std::string delay_text(const Setting& delay) {
    std::string low = std::to_string(static_cast<int>(delay.float_val));
    std::string high = std::to_string(static_cast<int>(delay.high_val));

    return (delay.high_val > delay.float_val ? low + "-" + high : low) + delay.suffix;
}

std::string detail_of(Module& module) {
    Setting* ground = module.setting("Ground Delay");
    Setting* air = module.setting("Air Delay");

    if(ground && air) {
        return delay_text(*ground) + " " + delay_text(*air);
    }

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

ImVec2 step_toward(ImVec2 from, ImVec2 to, float radius) {
    ImVec2 delta(to.x - from.x, to.y - from.y);
    float distance = std::sqrt(delta.x * delta.x + delta.y * delta.y);
    float amount = distance > 0.0f ? std::min(radius, distance * 0.5f) / distance : 0.0f;

    return ImVec2(from.x + delta.x * amount, from.y + delta.y * amount);
}

void draw_background(ImDrawList* draw_list, const std::vector<ImVec2>& outline, float background) {
    size_t last = outline.size() - 1;
    draw_list->PathLineTo(outline[0]);
    draw_list->PathLineTo(outline[1]);

    for(size_t i = 2; i < last; i++) {
        draw_list->PathLineTo(step_toward(outline[i], outline[i - 1], kRound));
        draw_list->PathBezierQuadraticCurveTo(outline[i], step_toward(outline[i], outline[i + 1], kRound), 8);
    }

    draw_list->PathLineTo(outline[last]);

    ImVector<ImVec2> edge = draw_list->_Path;
    ImDrawListFlags flags = draw_list->Flags;
    float wall = outline[0].x;
    draw_list->PathClear();
    draw_list->Flags &= ~ImDrawListFlags_AntiAliasedFill;

    for(int i = 1; i < edge.Size; i++) {
        ImVec2 from = edge[i - 1];
        ImVec2 to = edge[i];
        draw_list->AddQuadFilled(ImVec2(wall, from.y), from, to, ImVec2(wall, to.y), with_alpha(kBackground, background));
    }

    draw_list->Flags = flags;
    draw_list->AddPolyline(edge.Data, edge.Size, with_alpha(kOutline, background), 0, 1.0f);
}

std::vector<Row> collect_rows(Module& module_list, const Layout& layout, ImFont* font, ImFont* small_font) {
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
        float width = text_width(font, module.name) + kPadding * 2.0f + (layout.bar ? kBarWidth : 0.0f);

        if(!detail.empty()) {
            width += kDetailGap + text_width(small_font, detail);
        }

        rows.push_back({&module, detail, width, shown});
    }

    return rows;
}

void draw_row(ImDrawList* draw_list, const Row& row, const Layout& layout, float top, float bottom, ImVec2 min, ImVec2 max) {
    ImFont* font = Gui::instance().bold_font();
    ImFont* small_font = Gui::instance().small_font();
    ImU32 top_color = mix(kTopColor, kBottomColor, top);
    ImU32 bottom_color = mix(kTopColor, kBottomColor, bottom);
    float bar_x = layout.left ? min.x : max.x - kBarWidth;
    float text_x = (layout.left ? max.x - row.width : min.x) + kPadding + (layout.bar && layout.left ? kBarWidth : 0.0f);
    float middle = (min.y + max.y) * 0.5f;
    put_text(draw_list, font, ImVec2(text_x, middle - font->FontSize * 0.5f - 0.5f), with_alpha(mix(kTopName, kBottomName, top), row.shown), row.module->name.c_str());

    if(!row.detail.empty()) {
        float detail_x = text_x + text_width(font, row.module->name) + kDetailGap;
        put_text(draw_list, small_font, ImVec2(detail_x, middle - small_font->FontSize * 0.5f), with_alpha(kDetail, row.shown), row.detail.c_str());
    }

    if(layout.bar) {
        draw_list->AddRectFilledMultiColor(ImVec2(bar_x, min.y), ImVec2(bar_x + kBarWidth, max.y), top_color, top_color, bottom_color, bottom_color);
    }
}

void render(Module& module_list) {
    ImFont* font = Gui::instance().bold_font();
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

    std::vector<Row> rows = collect_rows(module_list, layout, font, small_font);
    sort_rows(rows, static_cast<Sort>(module_list.setting("Sort")->mode_index));

    if(rows.empty()) {
        return;
    }

    ImDrawList* draw_list = ImGui::GetForegroundDrawList();
    ImVec2 display = ImGui::GetIO().DisplaySize;
    ImVec2 pivot(layout.left ? 0.0f : display.x, layout.bottom ? display.y : 0.0f);
    int start = draw_list->VtxBuffer.Size;
    std::vector<ImVec2> outline = {pivot};
    float y = pivot.y;

    for(const Row& row : rows) {
        float eased = ease_out(row.shown);
        float x = pivot.x + (layout.left ? row.width : -row.width) * eased;
        outline.push_back(ImVec2(x, y));
        y += (layout.bottom ? -kRowHeight : kRowHeight) * eased;
        outline.push_back(ImVec2(x, y));
    }

    outline.push_back(ImVec2(pivot.x, y));
    draw_background(draw_list, outline, layout.background);
    float height = std::fabs(y - pivot.y);

    for(size_t i = 0; i < rows.size(); i++) {
        ImVec2 outer = outline[i * 2 + 1];
        ImVec2 next = outline[i * 2 + 2];
        ImVec2 min(std::min(outer.x, pivot.x), std::min(outer.y, next.y));
        ImVec2 max(std::max(outer.x, pivot.x), std::max(outer.y, next.y));
        float list_top = layout.bottom ? y : pivot.y;
        draw_row(draw_list, rows[i], layout, (min.y - list_top) / height, (max.y - list_top) / height, min, max);
    }

    scale_vertices(draw_list, start, pivot, scale);
}
}
}
