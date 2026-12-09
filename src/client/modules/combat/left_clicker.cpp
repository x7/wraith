#include "../module.h"
#include "../../audio/click_sound.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"

#include <algorithm>
#include <chrono>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Left Clicker";
    module.category = "Combat";
    module.description = "Automatically clicks for you";
    module.settings.push_back(make_range("CPS", 10.0f, 14.0f, 6.0f, 20.0f));
    module.settings.push_back(make_mode("Mode", {"Regular", "Butterfly", "Jitter"}));
    module.settings.push_back(make_toggle("Allow Breaking Blocks", true));
    module.settings.push_back(make_toggle("Use Exhaust", true));
    module.settings.push_back(make_toggle("Click Sounds", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using Clock = std::chrono::steady_clock;

enum class ClickMode {
    Regular,
    Butterfly,
    Jitter
};

bool resolved = false;
jfieldID click_counter_fid = nullptr;

bool clicking = false;
int clicks = 0;
int burst = 0;
int next_delay = 0;
float exhaustion = 0.0f;
Clock::time_point last_click;

void update(JNIEnv* env, Module& module, bool playing) {
    Input& input = Input::instance();
    McNames& names = McNames::instance();
    Game& game = Game::instance();
    jobject minecraft = game.minecraft();
    jobject attack = input.keybind("key.attack");

    if(!attack) {
        return;
    }

    if(!resolved) {
        jclass minecraft_class = env->GetObjectClass(minecraft);
        click_counter_fid = jni_util::field_id(env, minecraft_class, names.left_click_counter_field, "I");
        resolved = true;
        env->DeleteLocalRef(minecraft_class);
    }

    bool mouse_down = input.raw_mouse_down(0) && !input.raw_mouse_down(1);
    bool should_click = playing && module.enabled && mouse_down && input.can_click_keybinds();

    if(clicking && !mouse_down) {
        input.set_keybind_down(env, attack, false);
    }

    bool check_block = should_click && module.setting("Allow Breaking Blocks")->bool_val;
    jobject mouse_over = check_block ? game.mouse_over(env) : nullptr;

    if(mouse_over && game.hit_of(env, mouse_over) == Hit::Block) {
        should_click = false;
    }

    jni_util::drop(env, {mouse_over});

    Clock::time_point now = Clock::now();

    if(should_click && !clicking) {
        clicks = 0;
        burst = 0;
        next_delay = 0;
        exhaustion *= 0.4f;
        last_click = now;
    }

    clicking = should_click;
    auto since_last = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_click).count();

    if(!clicking || since_last < next_delay) {
        return;
    }

    if(click_counter_fid) {
        env->SetIntField(minecraft, click_counter_fid, 0);
    }

    input.click_keybind(env, attack);

    ClickMode mode = static_cast<ClickMode>(module.setting("Mode")->mode_index);
    float base = 1000.0f / random_in_range(*module.setting("CPS"));
    float delay = std::clamp(random_gaussian(base, base * 0.08f), base * 0.7f, base * 1.3f);

    if(mode == ClickMode::Butterfly) {
        delay = clicks % 2 == 0 ? random_gaussian(base * 0.56f, base * 0.12f) : random_gaussian(base * 1.44f, base * 0.18f);
    }

    if(mode == ClickMode::Jitter && burst == 0 && random_between(0.0f, 1.0f) < 0.2f) {
        burst = static_cast<int>(random_between(1.0f, 4.0f));
    }

    if(mode == ClickMode::Jitter) {
        delay = burst > 0 ? random_gaussian(base * 0.65f, base * 0.08f) : random_gaussian(base, base * 0.15f);
        burst = std::max(burst - 1, 0);
    }

    if(module.setting("Use Exhaust")->bool_val) {
        exhaustion = std::min(exhaustion + random_between(0.0005f, 0.004f), 0.35f);

        if(random_between(0.0f, 1.0f) < 0.0125f) {
            exhaustion *= 0.7f;
        }

        delay *= 1.0f + exhaustion;
    }

    if(module.setting("Click Sounds")->bool_val) {
        click_sound::play(static_cast<click_sound::Style>(mode), delay, clicks);
    }

    clicks++;
    last_click = now;
    next_delay = static_cast<int>(std::max(delay, 15.0f));
}
}
}
