#include "../module.h"
#include "../../gui/gui.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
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

enum class Style {
    Flat,
    Box
};

enum class Coloring {
    Team,
    Distance
};

struct Options {
    Style style = Style::Flat;
    Coloring coloring = Coloring::Team;
    float max_distance = 64.0f;
    bool fill = true;
    bool health_bar = true;
    bool teammates = true;
    bool invisibles = false;
};

struct Target {
    double min[3];
    double max[3];
    ImU32 color;
    float health;
    ImVec2 low;
    ImVec2 high;
    bool shown;
    ImVec2 corner[8];
    bool corner_ok[8];
    ImVec2 bar_bottom;
    ImVec2 bar_top;
    bool bar_ok;
};

constexpr float kFill = 0.15f;
constexpr ImU32 kBarTrack = IM_COL32(0, 0, 0, 140);
constexpr float kBarWidth = 3.0f;
constexpr float kBarGap = 6.0f;
constexpr float kLine = 1.0f;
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

    if(!player::health(env, entity, hp, max_hp) || hp <= 0.0f) {
        return false;
    }

    if(!options.invisibles && player::invisible(env, entity)) {
        return false;
    }

    health = max_hp > 0.0f ? hp / max_hp : 1.0f;

    return options.teammates || !player::same_team(env, self, entity);
}

bool to_screen(const double point[3], ImVec2& out) {
    ImVec2 display = ImGui::GetIO().DisplaySize;
    float x = 0.0f;
    float y = 0.0f;

    if(!world_render::project(point, x, y)) {
        return false;
    }

    out = ImVec2(x * display.x, y * display.y);

    return true;
}

void side_point(const Target& target, const double cam[3], double offset, double y, double out[3]) {
    double mid_x = (target.min[0] + target.max[0]) * 0.5;
    double mid_z = (target.min[2] + target.max[2]) * 0.5;
    double dx = mid_x - cam[0];
    double dz = mid_z - cam[2];
    double len = std::max(std::sqrt(dx * dx + dz * dz), 0.001);
    out[0] = mid_x + dz / len * offset;
    out[1] = y;
    out[2] = mid_z - dx / len * offset;
}

bool screen_rect(Target& target, const double cam[3]) {
    double half = (target.max[0] - target.min[0]) * 0.5;
    target.low = ImVec2(FLT_MAX, FLT_MAX);
    target.high = ImVec2(-FLT_MAX, -FLT_MAX);

    for(int idx = 0; idx < 4; idx++) {
        double point[3];
        ImVec2 at;
        side_point(target, cam, idx & 1 ? half : -half, idx & 2 ? target.max[1] : target.min[1], point);

        if(!to_screen(point, at)) {
            return false;
        }

        target.low = ImVec2(std::min(target.low.x, at.x), std::min(target.low.y, at.y));
        target.high = ImVec2(std::max(target.high.x, at.x), std::max(target.high.y, at.y));
    }

    target.low = ImVec2(std::round(target.low.x), std::round(target.low.y));
    target.high = ImVec2(std::round(target.high.x), std::round(target.high.y));

    return true;
}

void project_bar(Target& target, const double cam[3]) {
    double side = (target.max[0] - target.min[0]) * 0.5 + kBarSide;
    double bottom[3];
    double top[3];
    side_point(target, cam, side, target.min[1], bottom);
    side_point(target, cam, side, target.max[1], top);
    target.bar_ok = to_screen(bottom, target.bar_bottom) && to_screen(top, target.bar_top);
}

void flat_bar(Target& target) {
    float x = target.low.x - kBarGap - kBarWidth * 0.5f;
    target.bar_bottom = ImVec2(x, target.high.y);
    target.bar_top = ImVec2(x, target.low.y);
    target.bar_ok = target.shown;
}

void project_corners(Target& target) {
    for(int corner = 0; corner < 8; corner++) {
        double point[3] = {corner & 1 ? target.max[0] : target.min[0], corner & 2 ? target.max[1] : target.min[1], corner & 4 ? target.max[2] : target.min[2]};
        target.corner_ok[corner] = to_screen(point, target.corner[corner]);
    }
}

void pad(Target& target) {
    double grow[3] = {kPadSide, 0.0, kPadSide};

    for(int k = 0; k < 3; k++) {
        target.min[k] -= grow[k];
        target.max[k] += grow[k];
    }

    target.max[1] += kPadTop;
}

double distance_to(const Target& target, const double cam[3]) {
    double sum = 0.0;

    for(int k = 0; k < 3; k++) {
        double gap = (target.min[k] + target.max[k]) * 0.5 - cam[k];
        sum += gap * gap;
    }

    return std::sqrt(sum);
}

void add_target(JNIEnv* env, jobject self, jobject entity, const world_render::View& view) {
    Target target{};

    if(!wanted(env, self, entity, target.health) || !world_render::shown_bounds(env, entity, view.partial, target.min, target.max)) {
        return;
    }

    pad(target);
    double dist = distance_to(target, view.cam);

    if(dist > options.max_distance) {
        return;
    }

    target.color = options.coloring == Coloring::Team ? team_color(player::team_colour(env, entity)) : distance_color(static_cast<float>(dist));
    project_corners(target);
    target.shown = screen_rect(target, view.cam);

    if(options.style == Style::Box) {
        project_bar(target, view.cam);
    }

    if(options.style == Style::Flat) {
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

void draw_flat(ImDrawList* draw_list, const Target& target) {
    if(options.fill) {
        draw_list->AddRectFilled(target.low, target.high, with_alpha(target.color, kFill));
    }

    draw_list->AddRect(target.low, target.high, target.color, 0.0f, 0, kLine);
}

float turn(ImVec2 a, ImVec2 b, ImVec2 c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

void half_hull(const std::vector<ImVec2>& points, std::vector<ImVec2>& out) {
    size_t base = out.size();

    for(const ImVec2& point : points) {
        while(out.size() >= base + 2 && turn(out[out.size() - 2], out.back(), point) <= 0.0f) {
            out.pop_back();
        }

        out.push_back(point);
    }

    out.pop_back();
}

std::vector<ImVec2> hull(const Target& target) {
    std::vector<ImVec2> points(target.corner, target.corner + 8);
    std::vector<ImVec2> out;
    std::sort(points.begin(), points.end(), [](ImVec2 a, ImVec2 b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });

    half_hull(points, out);
    std::reverse(points.begin(), points.end());
    half_hull(points, out);

    return out;
}

void fill_box(ImDrawList* draw_list, const Target& target) {
    bool all = std::all_of(target.corner_ok, target.corner_ok + 8, [](bool ok) {
        return ok;
    });

    if(!all) {
        return;
    }

    std::vector<ImVec2> shape = hull(target);
    draw_list->AddConvexPolyFilled(shape.data(), static_cast<int>(shape.size()), with_alpha(target.color, kFill));
}

void draw_box(ImDrawList* draw_list, const Target& target) {
    if(options.fill) {
        fill_box(draw_list, target);
    }

    for(const auto& edge : world_render::kBoxEdges) {
        if(target.corner_ok[edge[0]] && target.corner_ok[edge[1]]) {
            draw_list->AddLine(target.corner[edge[0]], target.corner[edge[1]], target.color, kLine);
        }
    }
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
        if(target.shown && options.style == Style::Flat) {
            draw_flat(draw_list, target);
        }

        if(options.style == Style::Box) {
            draw_box(draw_list, target);
        }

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
    options.style = static_cast<Style>(module.setting("Style")->mode_index);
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
