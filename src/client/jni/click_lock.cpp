#include "click_lock.h"
#include "game.h"
#include "jni_util.h"
#include "mc_mappings.h"
#include "../core/log.h"
#include "../input/input.h"

#include <vector>

namespace wraith::click_lock {
namespace {
struct Button {
    const char* description;
    jobject real = nullptr;
    jobject stand_in = nullptr;
    jfieldID setting = nullptr;
};

Button use = {"key.use"};
Button attack = {"key.attack"};
jobject settings = nullptr;
jfieldID presses_fid = nullptr;
jfieldID pressed_fid = nullptr;
bool learned = false;
bool taken = false;

void copy_field(JNIEnv* env, jobject from, jobject to, const jni_util::FieldInfo& field) {
    if(field.sig == "I") {
        env->SetIntField(to, field.id, env->GetIntField(from, field.id));
    }

    if(field.sig == "Z") {
        env->SetBooleanField(to, field.id, env->GetBooleanField(from, field.id));
    }

    if(field.sig[0] == 'L' || field.sig[0] == '[') {
        jobject value = env->GetObjectField(from, field.id);
        env->SetObjectField(to, field.id, value);
        jni_util::drop(env, {value});
    }
}

jobject copy_of(JNIEnv* env, jobject key) {
    jclass cls = env->GetObjectClass(key);
    jobject copy = env->AllocObject(cls);

    for(const jni_util::FieldInfo& field : copy ? jni_util::fields_of(jni_util::jvmti(env), cls) : std::vector<jni_util::FieldInfo>()) {
        copy_field(env, key, copy, field);
    }

    jobject global = copy && !jni_util::clear(env) ? env->NewGlobalRef(copy) : nullptr;
    jni_util::clear(env);
    jni_util::drop(env, {copy, cls});

    return global;
}

void learn_button(JNIEnv* env, Button& button) {
    jobject key = Input::instance().keybind(button.description);
    jclass cls = env->GetObjectClass(settings);

    for(const jni_util::FieldInfo& field : key ? jni_util::fields_of(jni_util::jvmti(env), cls) : std::vector<jni_util::FieldInfo>()) {
        jobject value = !button.setting && field.sig[0] == 'L' ? env->GetObjectField(settings, field.id) : nullptr;
        button.setting = value && env->IsSameObject(value, key) ? field.id : button.setting;
        jni_util::drop(env, {value});
    }

    jni_util::drop(env, {cls});

    if(button.setting) {
        button.real = env->NewGlobalRef(key);
        button.stand_in = copy_of(env, key);
    }
}

void learn(JNIEnv* env) {
    McNames& names = McNames::instance();
    jobject minecraft = Game::instance().minecraft();
    jclass mc_cls = env->GetObjectClass(minecraft);
    jclass key_cls = env->GetObjectClass(Input::instance().keybind(use.description));
    jfieldID settings_fid = jni_util::field_id(env, mc_cls, names.settings_field, names.settings_sig);
    jobject found = settings_fid ? env->GetObjectField(minecraft, settings_fid) : nullptr;
    presses_fid = jni_util::field_id(env, key_cls, names.keybind_press_time_field, "I");
    pressed_fid = jni_util::field_id(env, key_cls, names.keybind_pressed_field, "Z");
    learned = true;

    if(found && presses_fid && pressed_fid) {
        settings = env->NewGlobalRef(found);
        learn_button(env, use);
        learn_button(env, attack);
    }

    jni_util::drop(env, {found, key_cls, mc_cls});
    wraith_log << "[Wraith] Click lock: use=" << (use.stand_in != nullptr) << " attack=" << (attack.stand_in != nullptr) << std::endl;
}

void swap_in(JNIEnv* env, const Button& button) {
    if(!button.stand_in) {
        return;
    }

    env->SetBooleanField(button.stand_in, pressed_fid, JNI_FALSE);
    env->SetIntField(button.stand_in, presses_fid, 0);
    env->SetObjectField(settings, button.setting, button.stand_in);
}

void swap_out(JNIEnv* env, const Button& button) {
    if(!button.stand_in) {
        return;
    }

    env->SetIntField(button.real, presses_fid, 0);
    env->SetObjectField(settings, button.setting, button.real);
}

bool set_presses(JNIEnv* env, int presses) {
    if(taken) {
        env->SetIntField(use.stand_in, presses_fid, presses);
    }

    return taken;
}
}

void take(JNIEnv* env) {
    if(taken || !Input::instance().keybind(use.description)) {
        return;
    }

    if(!learned) {
        learn(env);
    }

    if(!use.stand_in) {
        return;
    }

    swap_in(env, use);
    swap_in(env, attack);
    taken = true;
}

void release(JNIEnv* env) {
    if(!taken) {
        return;
    }

    swap_out(env, use);
    swap_out(env, attack);
    taken = false;
}

bool click(JNIEnv* env) {
    return set_presses(env, 1);
}

bool clear(JNIEnv* env) {
    return set_presses(env, 0);
}
}
