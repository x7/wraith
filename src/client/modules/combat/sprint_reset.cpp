#include "../module.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Sprint Reset";
    module.category = "Combat";
    module.description = "W-taps after each hit for full knockback";
    Setting delay = make_slider("Delay", 0.0f, 0.0f, 250.0f, 5.0f);
    delay.suffix = "ms";
    Setting duration = make_slider("Duration", 100.0f, 50.0f, 300.0f, 5.0f);
    duration.suffix = "ms";
    module.settings.push_back(delay);
    module.settings.push_back(duration);
    module.settings.push_back(make_toggle("Randomize", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using Clock = std::chrono::steady_clock;

enum class Phase {
    Idle,
    Waiting,
    Tapping,
    Resprint
};

constexpr auto kClickWindow = std::chrono::milliseconds(300);
constexpr auto kResprintWindow = std::chrono::milliseconds(150);
constexpr float kMinTapMs = 50.0f;
constexpr float kDelaySpread = 0.25f;
constexpr float kDurationSpread = 0.15f;
constexpr int kFreshHurt = 7;

Phase phase = Phase::Idle;
Clock::time_point last_click;
Clock::time_point tap_start;
Clock::time_point tap_end;
Clock::time_point resprint_end;
int prev_hurt = 0;
bool sprint_at_click = false;

int target_hurt(JNIEnv* env) {
    Game& game = Game::instance();
    jobject mouse_over = game.mouse_over(env);
    jobject target = game.hit_of(env, mouse_over) == Hit::Entity ? game.hit_entity(env, mouse_over) : nullptr;
    int hurt = player::is_living(env, target) ? player::hurt_time(env, target) : 0;
    jni_util::drop(env, {target, mouse_over});

    return hurt;
}

bool landed_hit(JNIEnv* env, Clock::time_point now) {
    int hurt = target_hurt(env);
    bool rising = hurt > prev_hurt && hurt >= kFreshHurt;
    prev_hurt = hurt;

    return rising && now - last_click <= kClickWindow;
}

void press(JNIEnv* env, const char* name, bool down) {
    jobject key = Input::instance().keybind(name);

    if(key) {
        Input::instance().set_keybind_down(env, key, down);
    }
}

bool held(JNIEnv* env, const char* name) {
    jobject key = Input::instance().keybind(name);

    return key && Input::instance().keybind_held(env, key);
}

void start_tap(Module& module, Clock::time_point now) {
    float delay = module.setting("Delay")->float_val;
    float duration = module.setting("Duration")->float_val;

    if(module.setting("Randomize")->bool_val) {
        delay += std::fabs(random_gaussian(0.0f, delay * kDelaySpread));
        duration = std::max(random_gaussian(duration, duration * kDurationSpread), kMinTapMs);
    }

    tap_start = now + std::chrono::milliseconds(static_cast<int>(delay));
    tap_end = tap_start + std::chrono::milliseconds(static_cast<int>(duration));
    phase = Phase::Waiting;
}

void resprint(JNIEnv* env, jobject player, Clock::time_point now) {
    bool sprinting = player::sprinting(env, player);
    bool forward = held(env, "key.forward");

    if(sprinting || !forward || now >= resprint_end) {
        Input::instance().release_keybind(env, "key.sprint");
        phase = Phase::Idle;

        return;
    }

    press(env, "key.sprint", true);
}

void give_back_keys(JNIEnv* env) {
    if(phase == Phase::Tapping) {
        Input::instance().release_keybind(env, "key.forward");
    }

    if(phase == Phase::Resprint) {
        Input::instance().release_keybind(env, "key.sprint");
    }

    phase = Phase::Idle;
}

void tap(JNIEnv* env, Clock::time_point now) {
    if(now < tap_end) {
        press(env, "key.forward", false);

        return;
    }

    Input::instance().release_keybind(env, "key.forward");
    resprint_end = now + kResprintWindow;
    phase = Phase::Resprint;
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject player = module.enabled && playing ? Game::instance().local_player(env) : nullptr;

    if(!player) {
        give_back_keys(env);

        return;
    }

    Input& input = Input::instance();
    Clock::time_point now = Clock::now();
    bool sprinting = player::sprinting(env, player);
    sprint_at_click = input.raw_mouse_clicked(0) ? sprinting : sprint_at_click;
    last_click = input.raw_mouse_down(0) ? now : last_click;
    bool hit = landed_hit(env, now);

    bool ready_to_tap = (sprinting || sprint_at_click) && held(env, "key.forward");

    if(phase == Phase::Idle && hit && ready_to_tap) {
        sprint_at_click = false;
        start_tap(module, now);
    }

    if(phase == Phase::Waiting && now >= tap_start) {
        phase = Phase::Tapping;
    }

    if(phase == Phase::Tapping) {
        tap(env, now);
    }

    if(phase == Phase::Resprint) {
        resprint(env, player, now);
    }

    env->DeleteLocalRef(player);
}
}
}
