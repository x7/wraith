#include "../module.h"
#include "../../gui/gui.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"
#include "esp_box.h"
#include "../utility/anti_bot.h"

#include <imgui.h>

#include <algorithm>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);
void render(Module& module);

Module create() {
    Module module;
    module.name = "Player ESP";
    module.category = "Visuals";
    module.description = "Draws boxes around players through walls";
    Setting distance = make_slider("Max Distance", 64.0f, 8.0f, 256.0f, 8.0f);
    distance.suffix = "m";
    module.settings.push_back(make_mode("Style", {"2D", "3D"}));
    module.settings.push_back(make_mode("Color", {"Team", "Distance"}));
    module.settings.push_back(distance);
    module.settings.push_back(make_toggle("Fill", true));
    module.settings.push_back(make_toggle("Health Bar", true));
    module.settings.push_back(make_toggle("Teammates", true));
    module.settings.push_back(make_toggle("Invisibles", false));
    module.update = update;
    module.render = render;

    return module;
}

RegisterModule registration(create);

enum class Coloring {
    Team,
    Distance
};

struct Options {
    esp::Style style = esp::Style::Flat;
    Coloring coloring = Coloring::Team;
    float max_distance = 64.0f;
    bool fill = true;
    bool health_bar = true;
    bool teammates = true;
    bool invisibles = false;
};

struct Target {
    esp::Box box;
    float health;
    ImVec2 bar_bottom;
    ImVec2 bar_top;
    bool bar_ok;
};

constexpr ImU32 kBarTrack = IM_COL32(0, 0, 0, 140);
constexpr float kBarWidth = 3.0f;
constexpr float kBarGap = 6.0f;
constexpr double kBarSide = 0.3;
constexpr double kPadSide = 0.15;
constexpr double kPadTop = 0.2;

std::vector<Target> targets;
Options options;
bool fresh = false;
bool active = false;
bool overlay_live = false;
bool covered = false;

bool wanted(JNIEnv* env, jobject self, jobject entity, float& health) {
    float hp = 0.0f;
    float max_hp = 0.0f;

    if(!entity || env->IsSameObject(entity, self) || player::kind_of(env, entity) != player::Kind::Player) {
        return false;
    }

    if(anti_bot::is_bot(env, entity)) {
        return false;
    }

    if(!player::health(env, entity, hp, max_hp) || hp <= 0.0f) {
        return false;
    }

    if(!options.invisibles && player::invisible(env, entity)) {
        return false;
    }

    health = max_hp > 0.0f ? hp / max_hp : 1.0f;

    return options.teammates || !player::same_team(env, self, entity);
}

void project_bar(Target& target, const double cam[3]) {
    const esp::Box& box = target.box;
    double side = (box.max[0] - box.min[0]) * 0.5 + kBarSide;
    double bottom[3];
    double top[3];
    esp::side_point(box, cam, side, box.min[1], bottom);
    esp::side_point(box, cam, side, box.max[1], top);
    target.bar_ok = esp::to_screen(bottom, target.bar_bottom) && esp::to_screen(top, target.bar_top);
}

void flat_bar(Target& target) {
    float x = target.box.low.x - kBarGap - kBarWidth * 0.5f;
    target.bar_bottom = ImVec2(x, target.box.high.y);
    target.bar_top = ImVec2(x, target.box.low.y);
    target.bar_ok = target.box.shown;
}

void add_target(JNIEnv* env, jobject self, jobject entity, const world_render::View& view) {
    Target target{};
    esp::Box& box = target.box;

    if(!wanted(env, self, entity, target.health) || !world_render::shown_bounds(env, entity, view.partial, box.min, box.max)) {
        return;
    }

    esp::grow(box, kPadSide, kPadTop);
    double dist = esp::distance_to(box, view.cam);

    if(dist > options.max_distance) {
        return;
    }

    box.color = options.coloring == Coloring::Team ? team_color(player::team_colour(env, entity)) : distance_color(static_cast<float>(dist));
    esp::project(box, view.cam);

    if(options.style == esp::Style::Box) {
        project_bar(target, view.cam);
    }

    if(options.style == esp::Style::Flat) {
        flat_bar(target);
    }

    targets.push_back(target);
}

void collect(JNIEnv* env, const world_render::View& view) {
    if(!active || !view.through) {
        return;
    }

    targets.clear();
    jobject self = Game::instance().local_player(env);
    jobject world = self ? player::world(env) : nullptr;
    jobjectArray all = world ? player::entities(env, world) : nullptr;
    jsize count = all ? env->GetArrayLength(all) : 0;

    for(jsize idx = 0; idx < count; idx++) {
        jobject entity = env->GetObjectArrayElement(all, idx);
        add_target(env, self, entity, view);
        jni_util::drop(env, {entity});
    }

    jni_util::drop(env, {all, world, self});
    fresh = true;
}

void draw_health(ImDrawList* draw_list, const Target& target) {
    float pct = std::clamp(target.health, 0.0f, 1.0f);
    ImVec2 fill(target.bar_bottom.x + (target.bar_top.x - target.bar_bottom.x) * pct, target.bar_bottom.y + (target.bar_top.y - target.bar_bottom.y) * pct);
    draw_list->AddLine(target.bar_bottom, target.bar_top, kBarTrack, kBarWidth + 2.0f);
    draw_list->AddLine(target.bar_bottom, fill, health_color(pct), kBarWidth);
}

void draw_targets(ImDrawList* draw_list) {
    bool show = active && fresh;
    fresh = false;

    if(!show) {
        return;
    }

    for(const Target& target : targets) {
        esp::draw(draw_list, target.box, options.style, options.fill);

        if(target.bar_ok && options.health_bar) {
            draw_health(draw_list, target);
        }
    }
}

void render(Module&) {
    if(!overlay_live && !covered) {
        draw_targets(ImGui::GetBackgroundDrawList());
    }
}

void update(JNIEnv* env, Module& module, bool) {
    options.style = static_cast<esp::Style>(module.setting("Style")->mode_index);
    options.coloring = static_cast<Coloring>(module.setting("Color")->mode_index);
    options.max_distance = module.setting("Max Distance")->float_val;
    options.fill = module.setting("Fill")->bool_val;
    options.health_bar = module.setting("Health Bar")->bool_val;
    options.teammates = module.setting("Teammates")->bool_val;
    options.invisibles = module.setting("Invisibles")->bool_val;
    active = module.enabled && world_render::ready(env, collect);
    overlay_live = active && world_render::overlay(env, draw_targets);
    covered = world_render::hud_covered(env);
}
}
}
