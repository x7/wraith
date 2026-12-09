#include "../module.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Fast Mine";
    module.category = "Utility";
    module.description = "Breaks blocks faster and shortens the delay after a break";
    Setting speed = make_slider("Speed", 2.0f, 1.0f, 2.0f, 0.01f);
    speed.suffix = "x";
    Setting delay = make_slider("Break Delay", 0.0f, 0.0f, 250.0f, 50.0f);
    delay.suffix = "ms";
    module.settings.push_back(speed);
    module.settings.push_back(delay);
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class State {
    Unknown,
    Ready,
    Unavailable
};

State state = State::Unknown;
jfieldID controller_fid = nullptr;
jfieldID damage_fid = nullptr;
jfieldID delay_fid = nullptr;
bool has_last = false;
float last_progress = 0.0f;

void remember(std::vector<std::string>& names, const std::string& name) {
    if(std::find(names.begin(), names.end(), name) == names.end()) {
        names.push_back(name);
    }
}

void collect(const std::vector<class_patch::Instruction>& code, const std::string& owner, std::vector<std::string>& damage,
    std::vector<std::string>& delay) {
    for(size_t i = 0; i < code.size(); i++) {
        bool own = code[i].owner == owner;
        bool compared = i + 2 < code.size() && code[i + 1].op == 0x0C && code[i + 2].op == 0x95;

        if(own && code[i].op == 0xB4 && code[i].desc == "F" && compared) {
            remember(damage, code[i].name);
        }

        if(own && code[i].op == 0xB5 && code[i].desc == "I" && code[i].prev == 0x08) {
            remember(delay, code[i].name);
        }
    }
}

bool learn_class(JNIEnv* env, jclass cls) {
    jvmtiEnv* jvmti = jni_util::jvmti(env);
    std::string owner = jni_util::class_name(jvmti, cls);
    std::vector<std::string> damage;
    std::vector<std::string> delay;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
        if(!(method.mods & jni_util::kNoBody)) {
            collect(class_patch::live_code(jvmti, cls, method.id), owner, damage, delay);
        }
    }

    if(damage.size() != 1 || delay.size() != 1) {
        return false;
    }

    damage_fid = jni_util::field_id(env, cls, damage[0].c_str(), "F");
    delay_fid = jni_util::field_id(env, cls, delay[0].c_str(), "I");

    return damage_fid && delay_fid;
}

bool learn_controller(JNIEnv* env, jclass cls) {
    bool found = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        found = learn_class(env, current);

        return found;
    });

    return found;
}

bool controller_in(JNIEnv* env, jobject minecraft, const jni_util::FieldInfo& field) {
    bool game_object = field.sig[0] == 'L' && field.sig.rfind("Ljava/", 0) != 0;
    jobject value = game_object ? env->GetObjectField(minecraft, field.id) : nullptr;
    jclass cls = value ? env->GetObjectClass(value) : nullptr;
    bool found = cls && learn_controller(env, cls);
    jni_util::drop(env, {cls, value});

    return found;
}

bool ready(JNIEnv* env) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    jobject minecraft = Game::instance().minecraft();
    jclass cls = env->GetObjectClass(minecraft);

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        if(!controller_fid && controller_in(env, minecraft, field)) {
            controller_fid = field.id;
        }
    }

    env->DeleteLocalRef(cls);
    state = controller_fid ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Fast Mine: controller " << (controller_fid ? "found" : "not found") << std::endl;

    return controller_fid != nullptr;
}

void cap_delay(JNIEnv* env, jobject controller, Module& module) {
    jint ticks = static_cast<jint>(std::lround(module.setting("Break Delay")->float_val / 50.0f));

    if(env->GetIntField(controller, delay_fid) > ticks) {
        env->SetIntField(controller, delay_fid, ticks);
    }
}

void speed_up(JNIEnv* env, jobject controller, Module& module) {
    float progress = env->GetFloatField(controller, damage_fid);
    float gained = has_last ? progress - last_progress : 0.0f;
    has_last = true;
    last_progress = progress;

    if(gained <= 0.0001f) {
        return;
    }

    float boosted = std::min(1.0f, progress + gained * (module.setting("Speed")->float_val - 1.0f));
    env->SetFloatField(controller, damage_fid, boosted);
    last_progress = boosted;
}

void update(JNIEnv* env, Module& module, bool playing) {
    bool active = module.enabled && playing && ready(env);
    jobject controller = active ? env->GetObjectField(Game::instance().minecraft(), controller_fid) : nullptr;

    if(!controller) {
        has_last = false;

        return;
    }

    cap_delay(env, controller, module);
    speed_up(env, controller, module);
    env->DeleteLocalRef(controller);
}
}
}
