#include "../module.h"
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
    module.name = "Right Clicker";
    module.category = "Combat";
    module.description = "Automatically right clicks for you";
    module.settings.push_back(make_range("CPS", 8.0f, 12.0f, 1.0f, 20.0f));
    module.settings.push_back(make_toggle("Allow Single Clicks", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using Clock = std::chrono::steady_clock;

bool resolved = false;
jfieldID delay_timer_fid = nullptr;

bool clicking = false;
bool was_held = false;
int next_delay = 0;
Clock::time_point hold_start;
Clock::time_point last_click;

void update(JNIEnv* env, Module& module, bool playing) {
    Input& input = Input::instance();
    jobject minecraft = Game::instance().minecraft();
    jobject use = input.keybind("key.use");

    if(!use) {
        return;
    }

    if(!resolved) {
        jclass minecraft_class = env->GetObjectClass(minecraft);
        delay_timer_fid = jni_util::field_id(env, minecraft_class, McNames::instance().right_click_delay_field, "I");
        resolved = true;
        env->DeleteLocalRef(minecraft_class);
    }

    Clock::time_point now = Clock::now();
    bool mouse_down = input.raw_mouse_down(1);

    if(mouse_down && !was_held) {
        hold_start = now;
    }

    was_held = mouse_down;
    auto held_for = std::chrono::duration_cast<std::chrono::milliseconds>(now - hold_start).count();
    bool waiting = module.setting("Allow Single Clicks")->bool_val && held_for < 500;
    bool should_click = playing && module.enabled && mouse_down && !waiting && input.can_click_keybinds();

    if(clicking && !should_click) {
        input.set_keybind_down(env, use, mouse_down);
    }

    if(should_click && !clicking) {
        next_delay = 0;
        last_click = now;
    }

    clicking = should_click;
    auto since_last = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_click).count();

    if(!clicking || since_last < next_delay) {
        return;
    }

    if(delay_timer_fid) {
        env->SetIntField(minecraft, delay_timer_fid, 0);
    }

    input.click_keybind(env, use);

    float base = 1000.0f / random_in_range(*module.setting("CPS"));
    float delay = random_gaussian(base, base * 0.1f);

    if(random_between(0.0f, 1.0f) < 0.03f) {
        delay *= 1.0f + random_gaussian(0.0f, 0.12f);
    }

    last_click = now;
    next_delay = static_cast<int>(std::max(delay, 20.0f));
}
}
}
