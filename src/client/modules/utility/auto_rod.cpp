#include "../module.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <chrono>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Auto Rod";
    module.category = "Utility";
    module.description = "Swaps to your rod, throws it, reels it back in and swaps back when you press the bind";
    module.bind_only = true;
    Setting retract = make_slider("Retract Delay", 500.0f, 100.0f, 2000.0f, 50.0f);
    retract.suffix = "ms";
    module.settings.push_back(retract);
    module.update = update;

    return module;
}

RegisterModule registration(create);

using Clock = std::chrono::steady_clock;

enum class Step {
    Idle,
    Thrown,
    Reeled
};

constexpr int kRodId = 346;
constexpr long kSwapBackMs = 100;

Step step = Step::Idle;
int old_slot = 0;
Clock::time_point step_at;

int rod_slot(JNIEnv* env, jobject player) {
    for(int slot = 0; slot < player::kHotbarSize; slot++) {
        if(player::slot_item(env, player, slot) == kRodId) {
            return slot;
        }
    }

    return -1;
}

void use_rod(JNIEnv* env, Step next) {
    Input& input = Input::instance();
    jobject use = input.keybind("key.use");
    input.click_keybind(env, use);
    input.set_keybind_down(env, use, input.raw_mouse_down(1));
    step = next;
    step_at = Clock::now();
}

void throw_rod(JNIEnv* env, jobject player) {
    Input& input = Input::instance();
    int slot = input.keybind("key.use") && input.can_click_keybinds() ? rod_slot(env, player) : -1;

    if(slot < 0) {
        return;
    }

    old_slot = player::held_slot(env, player);
    player::select_slot(env, player, slot);
    use_rod(env, Step::Thrown);
}

void advance(JNIEnv* env, jobject player, long retract_ms) {
    long waited = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - step_at).count();

    if(player::held_item(env, player) != kRodId) {
        step = Step::Idle;

        return;
    }

    if(step == Step::Thrown && waited >= retract_ms) {
        use_rod(env, Step::Reeled);

        return;
    }

    if(step == Step::Reeled && waited >= kSwapBackMs) {
        player::select_slot(env, player, old_slot);
        step = Step::Idle;
    }
}

void update(JNIEnv* env, Module& module, bool playing) {
    bool pressed = module.enabled && playing;
    module.enabled = false;
    jobject player = Game::instance().local_player(env);

    if(!player) {
        step = Step::Idle;

        return;
    }

    if(pressed && step == Step::Idle) {
        throw_rod(env, player);
    }

    if(step != Step::Idle) {
        advance(env, player, static_cast<long>(module.setting("Retract Delay")->float_val));
    }

    env->DeleteLocalRef(player);
}
}
}
