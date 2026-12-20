#include "../module.h"
#include "../../gui/gui.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"
#include "../utility/anti_bot.h"

#include <imgui.h>

#include <cmath>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Tracers";
    module.category = "Visuals";
    module.description = "Draws lines from your crosshair to players";
    Setting distance = make_slider("Max Distance", 64.0f, 8.0f, 256.0f, 8.0f);
    distance.suffix = "m";
    Setting thickness = make_slider("Thickness", 1.5f, 1.0f, 5.0f, 0.5f);
    thickness.suffix = "px";
    module.settings.push_back(make_mode("Color", {"Team", "Distance"}));
    module.settings.push_back(make_mode("Target", {"Body", "Feet", "Head"}));
    module.settings.push_back(distance);
    module.settings.push_back(thickness);
    module.settings.push_back(make_toggle("Fade", true));
    module.settings.push_back(make_toggle("Teammates", true));
    module.settings.push_back(make_toggle("Invisibles", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class Coloring {
    Team,
    Distance
};

enum class Aim {
    Body,
    Feet,
    Head
};

struct Options {
    Coloring coloring = Coloring::Team;
    Aim aim = Aim::Body;
    float max_distance = 64.0f;
    float thickness = 1.5f;
    bool fade = true;
    bool teammates = true;
    bool invisibles = false;
};

constexpr float kAlpha = 0.85f;
constexpr float kFadedAlpha = 0.25f;
constexpr double kCrosshairDepth = 1.0;

Options options;
bool active = false;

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

    if(!options.invisibles && player::invisible(env, entity)) {
        return false;
    }

    return options.teammates || !player::same_team(env, self, entity);
}

bool crosshair(const double cam[3], double out[3]) {
    double eye[3];
    float modelview[16];

    if(!world_render::eye(eye) || !world_render::modelview(modelview)) {
        return false;
    }

    for(int k = 0; k < 3; k++) {
        out[k] = eye[k] - cam[k] - modelview[k * 4 + 2] * kCrosshairDepth;
    }

    return true;
}

void end_point(const double min[3], const double max[3], double out[3]) {
    double heights[] = {(min[1] + max[1]) * 0.5, min[1], max[1]};
    out[0] = (min[0] + max[0]) * 0.5;
    out[1] = heights[static_cast<int>(options.aim)];
    out[2] = (min[2] + max[2]) * 0.5;
}

void add_tracer(JNIEnv* env, jobject self, jobject entity, const world_render::View& view, const double start[3]) {
    double min[3];
    double max[3];

    if(!wanted(env, self, entity) || !world_render::shown_bounds(env, entity, view.partial, min, max)) {
        return;
    }

    double end[3];
    end_point(min, max, end);
    double dx = end[0] - view.cam[0];
    double dy = end[1] - view.cam[1];
    double dz = end[2] - view.cam[2];
    float dist = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));

    if(dist > options.max_distance) {
        return;
    }

    ImU32 packed = options.coloring == Coloring::Team ? team_color(player::team_colour(env, entity)) : distance_color(dist);
    ImVec4 rgba = ImGui::ColorConvertU32ToFloat4(packed);
    float rgb[3] = {rgba.x, rgba.y, rgba.z};
    float alpha = options.fade ? kAlpha + (kFadedAlpha - kAlpha) * dist / options.max_distance : kAlpha;
    world_render::color(rgb, alpha);
    world_render::vertex(start[0], start[1], start[2]);
    world_render::vertex(dx, dy, dz);
}

void draw(JNIEnv* env, const world_render::View& view) {
    double start[3];

    if(!active || !view.through || !crosshair(view.cam, start)) {
        return;
    }

    jobject self = Game::instance().local_player(env);
    jobject world = self ? player::world(env) : nullptr;
    jobjectArray all = world ? player::entities(env, world) : nullptr;
    jsize count = all ? env->GetArrayLength(all) : 0;
    world_render::begin_lines(true, options.thickness);

    for(jsize idx = 0; idx < count; idx++) {
        jobject entity = env->GetObjectArrayElement(all, idx);
        add_tracer(env, self, entity, view, start);
        jni_util::drop(env, {entity});
    }

    world_render::end_lines();
    jni_util::drop(env, {all, world, self});
}

void update(JNIEnv* env, Module& module, bool) {
    options.coloring = static_cast<Coloring>(module.setting("Color")->mode_index);
    options.aim = static_cast<Aim>(module.setting("Target")->mode_index);
    options.max_distance = module.setting("Max Distance")->float_val;
    options.thickness = module.setting("Thickness")->float_val;
    options.fade = module.setting("Fade")->bool_val;
    options.teammates = module.setting("Teammates")->bool_val;
    options.invisibles = module.setting("Invisibles")->bool_val;
    active = module.enabled && world_render::ready(env, draw);
}
}
}
