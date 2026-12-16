#include "../module.h"
#include "../../gui/gui.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"
#include "../utility/anti_bot.h"

#include <imgui.h>

#include <cmath>
#include <cstdio>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);
void render(Module& module);

Module create() {
    Module module;
    module.name = "Pointers";
    module.category = "Visuals";
    module.description = "Arrows around your crosshair pointing at nearby players";
    Setting radius = make_slider("Radius", 60.0f, 20.0f, 200.0f, 5.0f);
    radius.suffix = "px";
    Setting size = make_slider("Size", 14.0f, 8.0f, 40.0f, 1.0f);
    size.suffix = "px";
    Setting range = make_slider("Range", 48.0f, 8.0f, 128.0f, 4.0f);
    range.suffix = "m";
    module.settings.push_back(make_mode("Style", {"Triangle", "Arrow"}));
    module.settings.push_back(make_mode("Color", {"Distance", "Team"}));
    module.settings.push_back(radius);
    module.settings.push_back(size);
    module.settings.push_back(range);
    module.settings.push_back(make_toggle("Teammates", true));
    module.settings.push_back(make_toggle("Show Distance", false));
    module.update = update;
    module.render = render;

    return module;
}

RegisterModule registration(create);

struct Pointer {
    float angle;
    float dist;
    ImU32 color;
};

enum class Style {
    Triangle,
    Arrow
};

enum class Coloring {
    Distance,
    Team
};

struct Options {
    Coloring coloring = Coloring::Distance;
    PointerLook look;
    float range = 48.0f;
    bool teammates = true;
    bool label = false;
};

constexpr double kDegrees = 180.0 / 3.14159265358979323846;

std::vector<Pointer> pointers;
bool fresh = false;
bool active = false;
bool overlay_live = false;
bool covered = false;
Options options;

bool wanted(JNIEnv* env, jobject self, jobject entity) {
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

    return options.teammates || !player::same_team(env, self, entity);
}

void add_pointer(JNIEnv* env, jobject self, jobject entity, const double me[3], float yaw, float partial) {
    double pos[3];

    if(!wanted(env, self, entity) || !world_render::position(env, entity, partial, pos)) {
        return;
    }

    double dx = pos[0] - me[0];
    double dz = pos[2] - me[2];
    double dist = std::sqrt(dx * dx + dz * dz + (pos[1] - me[1]) * (pos[1] - me[1]));

    if(dist > options.range) {
        return;
    }

    float angle = static_cast<float>(std::atan2(dz, dx) * kDegrees - 90.0) - yaw;
    ImU32 color = options.coloring == Coloring::Team ? team_color(player::team_colour(env, entity)) : distance_color(static_cast<float>(dist));
    pointers.push_back({angle, static_cast<float>(dist), color});
}

void collect(JNIEnv* env, const world_render::View& view) {
    if(!active || !view.through) {
        return;
    }

    pointers.clear();
    jobject self = Game::instance().local_player(env);
    double me[3];
    float yaw = 0.0f;
    float pitch = 0.0f;
    bool placed = self && world_render::position(env, self, view.partial, me) && player::view_angles(env, self, view.partial, yaw, pitch);
    jobject world = placed ? player::world(env) : nullptr;
    jobjectArray all = world ? player::entities(env, world) : nullptr;
    jsize count = all ? env->GetArrayLength(all) : 0;

    for(jsize idx = 0; idx < count; idx++) {
        jobject entity = env->GetObjectArrayElement(all, idx);
        add_pointer(env, self, entity, me, yaw, view.partial);
        jni_util::drop(env, {entity});
    }

    jni_util::drop(env, {all, world, self});
    fresh = true;
}

void draw_pointers(ImDrawList* draw_list) {
    bool show = active && fresh;
    fresh = false;

    if(!show) {
        return;
    }

    for(const Pointer& pointer : pointers) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%.0fm", pointer.dist);
        draw_pointer(draw_list, options.look, pointer.angle, pointer.color, options.label ? buf : nullptr);
    }
}

void render(Module&) {
    if(!overlay_live && !covered) {
        draw_pointers(ImGui::GetBackgroundDrawList());
    }
}

void update(JNIEnv* env, Module& module, bool) {
    options.look.arrow = static_cast<Style>(module.setting("Style")->mode_index) == Style::Arrow;
    options.coloring = static_cast<Coloring>(module.setting("Color")->mode_index);
    options.look.radius = module.setting("Radius")->float_val;
    options.look.size = module.setting("Size")->float_val;
    options.range = module.setting("Range")->float_val;
    options.teammates = module.setting("Teammates")->bool_val;
    options.label = module.setting("Show Distance")->bool_val;
    active = module.enabled && world_render::ready(env, collect);
    overlay_live = active && world_render::overlay(env, draw_pointers);
    covered = world_render::hud_covered(env);
}
}
}
