#include "../module.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"

#include <algorithm>
#include <chrono>
#include <random>

namespace wraith {
namespace {
using Clock = std::chrono::steady_clock;

bool resolved = false;
jfieldID pressed_fid = nullptr;
jfieldID press_time_fid = nullptr;
jfieldID key_code_fid = nullptr;
jfieldID click_counter_fid = nullptr;
jfieldID mouse_over_fid = nullptr;
jfieldID hit_type_fid = nullptr;
jmethodID on_tick = nullptr;
jmethodID set_key_state = nullptr;
jmethodID ordinal = nullptr;

bool clicking = false;
int clicks = 0;
int burst = 0;
int next_delay = 0;
float exhaustion = 0.0f;
Clock::time_point last_click;

std::mt19937 rng{std::random_device{}()};

float random(float low, float high) {
    return std::uniform_real_distribution<float>(low, high)(rng);
}

float gaussian(float mean, float spread) {
    return std::normal_distribution<float>(mean, spread)(rng);
}

void set_pressed(JNIEnv* env, jobject attack, jclass keybind_class, int key_code, bool down) {
    if(set_key_state && key_code != 0) {
        env->CallStaticVoidMethod(keybind_class, set_key_state, key_code, down);
        jni_util::clear(env);

        return;
    }

    if(pressed_fid) {
        env->SetBooleanField(attack, pressed_fid, down);
    }
}

void update(JNIEnv* env, Module& module, bool playing) {
    Input& input = Input::instance();
    McNames& names = McNames::instance();
    jobject minecraft = Game::instance().minecraft();
    jobject attack = input.keybind("key.attack");

    if(!attack) {
        return;
    }

    jclass keybind_class = env->GetObjectClass(attack);

    if(!resolved) {
        jclass minecraft_class = env->GetObjectClass(minecraft);
        jclass hit_class = names.object_mouse_over_sig ? names.find_class(env, jni_util::strip_sig(names.object_mouse_over_sig).c_str()) : nullptr;
        jclass enum_class = env->FindClass("java/lang/Enum");
        pressed_fid = jni_util::field_id(env, keybind_class, names.keybind_pressed_field, "Z");
        press_time_fid = jni_util::field_id(env, keybind_class, names.keybind_press_time_field, "I");
        key_code_fid = jni_util::field_id(env, keybind_class, names.keybind_code_field, "I");
        click_counter_fid = jni_util::field_id(env, minecraft_class, names.left_click_counter_field, "I");
        mouse_over_fid = jni_util::field_id(env, minecraft_class, names.object_mouse_over_field, names.object_mouse_over_sig);
        hit_type_fid = jni_util::field_id(env, hit_class, names.hit_type_field, names.hit_type_sig);
        ordinal = jni_util::method_id(env, enum_class, "ordinal", "()I");
        on_tick = names.on_tick_name ? env->GetStaticMethodID(keybind_class, names.on_tick_name, "(I)V") : nullptr;
        on_tick = jni_util::clear(env) ? nullptr : on_tick;
        set_key_state = names.set_key_state_name ? env->GetStaticMethodID(keybind_class, names.set_key_state_name, "(IZ)V") : nullptr;
        set_key_state = jni_util::clear(env) ? nullptr : set_key_state;
        resolved = true;
        jni_util::drop(env, {enum_class, hit_class, minecraft_class});
    }

    int key_code = key_code_fid ? env->GetIntField(attack, key_code_fid) : 0;
    bool mouse_down = input.raw_mouse_down(0) && !input.raw_mouse_down(1);
    bool should_click = playing && module.enabled && mouse_down && (on_tick || press_time_fid);

    if(clicking && !mouse_down) {
        set_pressed(env, attack, keybind_class, key_code, false);
    }

    bool check_block = should_click && module.setting("Allow Breaking Blocks")->bool_val && mouse_over_fid && hit_type_fid && ordinal;
    jobject mouse_over = check_block ? env->GetObjectField(minecraft, mouse_over_fid) : nullptr;
    jobject hit_type = mouse_over ? env->GetObjectField(mouse_over, hit_type_fid) : nullptr;

    if(hit_type && env->CallIntMethod(hit_type, ordinal) == 1) {
        should_click = false;
    }

    jni_util::clear(env);
    jni_util::drop(env, {hit_type, mouse_over});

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
        env->DeleteLocalRef(keybind_class);

        return;
    }

    bool ticked = on_tick && key_code != 0;
    int press_time = press_time_fid ? env->GetIntField(attack, press_time_fid) : 0;

    if(click_counter_fid) {
        env->SetIntField(minecraft, click_counter_fid, 0);
    }

    if(ticked) {
        env->CallStaticVoidMethod(keybind_class, on_tick, key_code);
        jni_util::clear(env);
    }

    if(press_time_fid && (!ticked || press_time == 0)) {
        env->SetIntField(attack, press_time_fid, press_time + 1);
    }

    set_pressed(env, attack, keybind_class, key_code, true);
    env->DeleteLocalRef(keybind_class);

    Setting* cps = module.setting("CPS");
    Setting* mode_setting = module.setting("Mode");
    const std::string& mode = mode_setting->modes[mode_setting->mode_index];
    float base = 1000.0f / random(cps->float_val, std::max(cps->high_val, cps->float_val + 0.01f));
    float delay = std::clamp(gaussian(base, base * 0.08f), base * 0.7f, base * 1.3f);

    if(mode == "Butterfly") {
        delay = clicks % 2 == 0 ? gaussian(base * 0.56f, base * 0.12f) : gaussian(base * 1.44f, base * 0.18f);
    }

    if(mode == "Jitter" && burst == 0 && random(0.0f, 1.0f) < 0.2f) {
        burst = static_cast<int>(random(1.0f, 4.0f));
    }

    if(mode == "Jitter") {
        delay = burst > 0 ? gaussian(base * 0.65f, base * 0.08f) : gaussian(base, base * 0.15f);
        burst = std::max(burst - 1, 0);
    }

    if(module.setting("Use Exhaust")->bool_val) {
        exhaustion = std::min(exhaustion + random(0.0005f, 0.004f), 0.35f);

        if(random(0.0f, 1.0f) < 0.0125f) {
            exhaustion *= 0.7f;
        }

        delay *= 1.0f + exhaustion;
    }

    clicks++;
    last_click = now;
    next_delay = static_cast<int>(std::max(delay, 15.0f));
}

Module create() {
    Module module;
    module.name = "Left Clicker";
    module.category = "Combat";
    module.description = "Automatically clicks for you";
    module.settings.push_back(make_range("CPS", 10.0f, 14.0f, 6.0f, 20.0f));
    module.settings.push_back(make_mode("Mode", {"Regular", "Butterfly", "Jitter"}));
    module.settings.push_back(make_toggle("Allow Breaking Blocks", true));
    module.settings.push_back(make_toggle("Use Exhaust", true));
    module.update = update;

    return module;
}

RegisterModule registration(create);
}
}
