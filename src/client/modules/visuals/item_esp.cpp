#include "../module.h"
#include "../../gui/gui.h"
#include "../../jni/game.h"
#include "../../jni/inventory.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"
#include "esp_box.h"

#include <imgui.h>

#include <cfloat>
#include <cmath>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);
void render(Module& module);

Module create() {
    Module module;
    module.name = "Item ESP";
    module.category = "Visuals";
    module.description = "Highlights dropped items through walls";
    Setting distance = make_slider("Max Distance", 32.0f, 8.0f, 128.0f, 8.0f);
    distance.suffix = "m";
    Setting scale = make_slider("Text Scale", 100.0f, 50.0f, 200.0f, 10.0f);
    scale.suffix = "%";
    module.settings.push_back(make_mode("Style", {"2D", "3D"}));
    module.settings.push_back(distance);
    module.settings.push_back(make_toggle("Fill", true));
    module.settings.push_back(make_toggle("Show Name", true));
    module.settings.push_back(make_toggle("Show Count", true));
    module.settings.push_back(scale);
    module.update = update;
    module.render = render;

    return module;
}

RegisterModule registration(create);

struct Options {
    esp::Style style = esp::Style::Flat;
    float max_distance = 32.0f;
    bool fill = true;
    bool show_name = true;
    bool show_count = true;
    float text_scale = 1.0f;
};

struct Loot {
    esp::Box box;
    std::string name;
    int count;
};

constexpr double kPadSide = 0.15;
constexpr double kPadTop = 0.35;
constexpr double kPadBottom = 0.05;
constexpr float kLabelGap = 3.0f;
constexpr float kLabelPad = 3.0f;
constexpr float kCountGap = 4.0f;
constexpr ImU32 kWhite = IM_COL32(255, 255, 255, 255);
constexpr ImU32 kLabelBack = IM_COL32(10, 11, 16, 150);
constexpr ImU32 kCountColor = IM_COL32(175, 178, 190, 255);

std::vector<Loot> loot;
Options options;
bool fresh = false;
bool active = false;
bool overlay_live = false;
bool covered = false;

bool fill_loot(JNIEnv* env, jobject entity, jobject stack, const world_render::View& view, Loot& item) {
    esp::Box& box = item.box;

    if(!world_render::shown_bounds(env, entity, view.partial, box.min, box.max)) {
        return false;
    }

    esp::grow(box, kPadSide, kPadTop);
    box.min[1] -= kPadBottom;
    double dist = esp::distance_to(box, view.cam);

    if(dist > options.max_distance) {
        return false;
    }

    player::StackInfo info;
    player::stack_info(env, stack, info);
    item.count = info.count;
    item.name = options.show_name ? inventory::display_name(env, stack) : "";
    box.color = kWhite;
    esp::project(box, view.cam);

    return true;
}

void collect(JNIEnv* env, const world_render::View& view) {
    if(!active || !view.through) {
        return;
    }

    loot.clear();
    jobject self = Game::instance().local_player(env);
    jobject world = self ? player::world(env) : nullptr;
    jobjectArray all = world ? player::entities(env, world) : nullptr;
    jsize count = all ? env->GetArrayLength(all) : 0;

    for(jsize idx = 0; idx < count; idx++) {
        jobject entity = env->GetObjectArrayElement(all, idx);
        jobject stack = inventory::dropped_stack(env, self, entity);
        Loot item{};

        if(stack && fill_loot(env, entity, stack, view, item)) {
            loot.push_back(item);
        }

        jni_util::drop(env, {stack, entity});
    }

    jni_util::drop(env, {all, world, self});
    fresh = true;
}

std::string count_text(const Loot& item) {
    return options.show_count ? "x" + std::to_string(item.count) : "";
}

void draw_label(ImDrawList* draw_list, ImFont* font, const Loot& item) {
    std::vector<Span> spans = parse_spans(item.name, kWhite);
    std::string count = count_text(item);

    if(!item.box.shown || (spans.empty() && count.empty())) {
        return;
    }

    float size = std::round(font->FontSize * options.text_scale);
    float pad = kLabelPad * options.text_scale;
    float gap = spans.empty() || count.empty() ? 0.0f : kCountGap * options.text_scale;
    float width = spans_width(font, size, spans) + gap + font->CalcTextSizeA(size, FLT_MAX, 0.0f, count.c_str()).x;
    float mid = (item.box.low.x + item.box.high.x) * 0.5f;
    ImVec2 min(std::round(mid - width * 0.5f - pad), std::round(item.box.low.y - kLabelGap - size - pad * 2.0f));
    ImVec2 max(min.x + width + pad * 2.0f, min.y + size + pad * 2.0f);
    draw_list->AddRectFilled(min, max, kLabelBack, 3.0f * options.text_scale);

    float x = draw_spans(draw_list, font, size, ImVec2(min.x + pad, min.y + pad), spans, 1.0f);
    draw_list->AddText(font, size, ImVec2(x + gap, min.y + pad), kCountColor, count.c_str());
}

void draw_loot(ImDrawList* draw_list) {
    ImFont* font = Gui::instance().small_font();
    bool show = active && fresh;
    fresh = false;

    if(!show) {
        return;
    }

    for(const Loot& item : loot) {
        esp::draw(draw_list, item.box, options.style, options.fill);

        if(font) {
            draw_label(draw_list, font, item);
        }
    }
}

void render(Module&) {
    if(!overlay_live && !covered) {
        draw_loot(ImGui::GetBackgroundDrawList());
    }
}

void update(JNIEnv* env, Module& module, bool) {
    options.style = static_cast<esp::Style>(module.setting("Style")->mode_index);
    options.max_distance = module.setting("Max Distance")->float_val;
    options.fill = module.setting("Fill")->bool_val;
    options.show_name = module.setting("Show Name")->bool_val;
    options.show_count = module.setting("Show Count")->bool_val;
    options.text_scale = module.setting("Text Scale")->float_val / 100.0f;
    active = module.enabled && world_render::ready(env, collect);
    overlay_live = active && world_render::overlay(env, draw_loot);
    covered = world_render::hud_covered(env);
}
}
}
