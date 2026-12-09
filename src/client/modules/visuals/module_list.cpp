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
    module.description = "Shows enabled modules in the top right";
    module.settings.push_back(make_toggle("Show Detail", true));
    module.render = render;

    return module;
}

RegisterModule registration(create);

constexpr float kRowHeight = 22.0f;
constexpr float kPadding = 8.0f;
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

void render(Module& module_list) {
    ImFont* font = Gui::instance().main_font();
    ImFont* small_font = Gui::instance().small_font();

    if(!font || !small_font) {
        return;
    }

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

    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        return a.width > b.width;
    });

    ImDrawList* draw_list = ImGui::GetForegroundDrawList();
    float screen_width = ImGui::GetIO().DisplaySize.x;
    float y = 0.0f;

    for(size_t i = 0; i < rows.size(); i++) {
        Row& row = rows[i];
        float eased = ease_out(row.shown);
        float x = screen_width - row.width + (1.0f - eased) * (row.width + 6.0f);
        float top = static_cast<float>(i) / rows.size();
        float bottom = static_cast<float>(i + 1) / rows.size();
        ImU32 top_color = with_alpha(mix(kTopColor, kBottomColor, top), row.shown);
        ImU32 bottom_color = with_alpha(mix(kTopColor, kBottomColor, bottom), row.shown);
        ImVec2 min(x, y);
        ImVec2 max(x + row.width, y + kRowHeight);

        draw_list->AddRectFilled(min, max, with_alpha(IM_COL32(11, 12, 16, 226), row.shown), 5.0f, i == 0 ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersBottomLeft);
        draw_list->AddRectFilledMultiColor(ImVec2(max.x - 3.0f, y), max, top_color, top_color, bottom_color, bottom_color);

        ImU32 name_color = with_alpha(mix(IM_COL32(176, 179, 255, 255), IM_COL32(220, 172, 255, 255), top), row.shown);
        float name_width = text_width(font, row.module->name);
        draw_list->AddText(font, font->FontSize, ImVec2(x + kPadding, y + (kRowHeight - font->FontSize) * 0.5f), name_color, row.module->name.c_str());

        if(!row.detail.empty()) {
            ImVec2 detail_pos(x + kPadding + name_width + 6.0f, y + (kRowHeight - small_font->FontSize) * 0.5f + 0.5f);
            draw_list->AddText(small_font, small_font->FontSize, detail_pos, with_alpha(IM_COL32(126, 129, 150, 255), row.shown), row.detail.c_str());
        }

        y += kRowHeight * eased;
    }
}
}
}
