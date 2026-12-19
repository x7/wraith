#include "../module.h"
#include "../../input/input.h"
#include "../../jni/attack.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <algorithm>
#include <chrono>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Sprint Reset";
    module.category = "Combat";
    module.description = "W-taps after each hit for full knockback";
    Setting delay = make_slider("Delay", 275.0f, 0.0f, 500.0f, 5.0f);
    delay.suffix = "ms";
    Setting duration = make_slider("Duration", 75.0f, 50.0f, 300.0f, 5.0f);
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

constexpr auto kResprintWindow = std::chrono::milliseconds(150);
constexpr float kMinTapMs = 50.0f;
constexpr float kMinDelayMs = 0.0f;
constexpr auto kCooldown = std::chrono::milliseconds(500);
constexpr float kDelaySpread = 0.25f;
constexpr float kDurationSpread = 0.15f;

Phase phase = Phase::Idle;
Clock::time_point attacked_at;
Clock::time_point tap_start;
Clock::time_point tap_end;
Clock::time_point resprint_end;
bool active = false;
bool sprint_hit = false;

void on_attack(JNIEnv* env, jobject target) {
    bool cooling = Clock::now() - attacked_at < kCooldown;

    if(!active || phase != Phase::Idle || cooling || !player::is_living(env, target)) {
        return;
    }

    jobject self = Game::instance().local_player(env);

    if(self && player::sprinting(env, self)) {
        sprint_hit = true;
        attacked_at = Clock::now();
    }

    jni_util::drop(env, {self});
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

void start_tap(Module& module, Clock::time_point hit_at) {
    float delay = module.setting("Delay")->float_val;
    float duration = module.setting("Duration")->float_val;

    if(module.setting("Randomize")->bool_val) {
        delay = std::max(random_gaussian(delay, delay * kDelaySpread), kMinDelayMs);
        duration = std::max(random_gaussian(duration, duration * kDurationSpread), kMinTapMs);
    }

    tap_start = hit_at + std::chrono::milliseconds(static_cast<int>(delay));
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

void let_forward_go(JNIEnv* env) {
    Input::instance().hold_up("key.forward", false);
    Input::instance().release_keybind(env, "key.forward");
}

void give_back_keys(JNIEnv* env) {
    if(phase == Phase::Tapping) {
        let_forward_go(env);
    }

    if(phase == Phase::Resprint) {
        Input::instance().release_keybind(env, "key.sprint");
    }

    phase = Phase::Idle;
}

void tap(JNIEnv* env, Clock::time_point now) {
    if(now < tap_end) {
        Input::instance().hold_up("key.forward", true);
        press(env, "key.forward", false);

        return;
    }

    let_forward_go(env);
    resprint_end = now + kResprintWindow;
    phase = Phase::Resprint;
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject player = module.enabled && playing ? Game::instance().local_player(env) : nullptr;
    active = player && attack::ready(env, player);
    attack::listen(on_attack);
    attack::use(env, attack::kSprintReset, active);

    if(!active) {
        sprint_hit = false;
        give_back_keys(env);
        jni_util::drop(env, {player});

        return;
    }

    Clock::time_point now = Clock::now();

    if(phase == Phase::Idle && sprint_hit && held(env, "key.forward")) {
        start_tap(module, attacked_at);
    }

    sprint_hit = false;

    if(phase == Phase::Waiting && !held(env, "key.forward")) {
        phase = Phase::Idle;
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
