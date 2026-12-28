#include "../module.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/packet_hold.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"
#include "../utility/pacer.h"
#include "enemies.h"
#include "weapons.h"

#include <chrono>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Setting ms_slider(const char* name, float value, float max, float step) {
    Setting slider = make_slider(name, value, 0.0f, max, step);
    slider.suffix = "ms";

    return slider;
}

Module create() {
    Module module;
    module.name = "Lag Range";
    module.category = "Combat";
    module.description = "Lags you while closing in so you get the first hit";
    module.settings.push_back(make_range("Range", 3.5f, 6.0f, 3.0f, 8.0f, 0.1f));
    module.settings.push_back(ms_slider("Max Delay", 200.0f, 1000.0f, 10.0f));
    module.settings.push_back(ms_slider("Cooldown", 500.0f, 2000.0f, 50.0f));
    module.settings.push_back(make_toggle("Release on Hit", true));
    module.settings.push_back(make_toggle("Holding Weapon", true));
    module.settings.push_back(make_toggle("Real Position", true));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using Clock = std::chrono::steady_clock;

constexpr float kIndicator[3] = {1.0f, 1.0f, 1.0f};
constexpr float kLineWidth = 1.5f;

bool holding = false;
bool show_real = false;
double real_min[3] = {};
double real_max[3] = {};
Clock::time_point hold_start;
Pacer cooldown;

void draw(JNIEnv*, const world_render::View& view) {
    if(!holding || !show_real) {
        return;
    }

    double min[3];
    double max[3];

    for(int k = 0; k < 3; k++) {
        min[k] = real_min[k] - view.cam[k];
        max[k] = real_max[k] - view.cam[k];
    }

    world_render::begin_lines(view.through, kLineWidth);
    world_render::color(kIndicator, 1.0f);
    world_render::box(min, max);
    world_render::end_lines();
}

bool attacking(JNIEnv* env) {
    Input& input = Input::instance();
    jobject attack = input.keybind("key.attack");

    if(!attack || !input.keybind_held(env, attack)) {
        return false;
    }

    Game& game = Game::instance();
    jobject over = game.mouse_over(env);
    bool on_entity = over && game.hit_of(env, over) == Hit::Entity;
    jni_util::drop(env, {over});

    return on_entity;
}

void set_hold(JNIEnv* env, Module& module, bool on, bool replay) {
    if(holding && !on) {
        cooldown.wait(static_cast<int>(module.setting("Cooldown")->float_val));
    }

    holding = on;
    packet_hold::claim(env, packet_hold::kLagRange, packet_hold::Outbound, on, replay);
}

bool should_release(JNIEnv* env, Module& module, double dist) {
    const Setting* range = module.setting("Range");
    long held = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - hold_start).count();

    if(held >= static_cast<long>(module.setting("Max Delay")->float_val)) {
        return true;
    }

    if(dist < range->float_val || dist > range->high_val) {
        return true;
    }

    return module.setting("Release on Hit")->bool_val && attacking(env);
}

void begin(JNIEnv* env, Module& module, jobject self) {
    if(!player::bounds(env, self, real_min, real_max)) {
        return;
    }

    hold_start = Clock::now();
    set_hold(env, module, true, true);
}

void step(JNIEnv* env, Module& module, jobject self) {
    double dist = enemies::nearby(env, self).distance;
    const Setting* range = module.setting("Range");
    bool weapon = !module.setting("Holding Weapon")->bool_val || weapons::holding(env, self);

    if(holding && (!weapon || should_release(env, module, dist))) {
        set_hold(env, module, false, true);
        return;
    }

    bool in_range = dist >= range->float_val && dist <= range->high_val;

    if(!holding && weapon && in_range && cooldown.due()) {
        begin(env, module, self);
    }
}

void update(JNIEnv* env, Module& module, bool playing) {
    bool in_world = Game::instance().in_world(env);
    show_real = module.enabled && module.setting("Real Position")->bool_val && world_render::ready(env, draw);
    jobject self = module.enabled && playing && packet_hold::ready(env) ? Game::instance().local_player(env) : nullptr;

    if(self) {
        step(env, module, self);
    }

    if(!self && holding) {
        set_hold(env, module, false, in_world);
    }

    jni_util::drop(env, {self});
}
}
}
