#include "../module.h"
#include "../../core/log.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/mc_mappings.h"
#include "../../jni/player.h"

#include <algorithm>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Timer";
    module.category = "Utility";
    module.description = "Speeds up or slows down the game's ticks";
    Setting speed = make_slider("Speed", 1.5f, 0.1f, 10.0f, 0.1f);
    speed.suffix = "x";
    module.settings.push_back(speed);
    module.settings.push_back(make_toggle("In Air", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class State {
    Unknown,
    Ready,
    Unavailable
};

const Names kTimer = {
    .mcp = "timer",
    .srg = "field_71428_T",
    .oneclient = "f_45385386",
    .cheatbreaker_1_7_10 = "IlIlIIIIlIlllllllIIIIIlIl",
    .cheatbreaker_1_8_9 = "IllIlIIllllIIlIlIlIllllII",
    .laby_1_7_10 = "field_1728",
    .fabric_1_7_10 = "field_3778",
    .fabric_1_8_9 = "field_3778",
    .vanilla_1_7_10 = "Q",
    .vanilla_1_8_9 = "Y",
};

const Names kTimerSpeed = {
    .mcp = "timerSpeed",
    .srg = "field_74278_d",
    .oneclient = "f_18308006",
    .cheatbreaker_1_7_10 = "IlIlIlllIIIIlIllIIIllllll",
    .cheatbreaker_1_8_9 = "IlIIlllllllllIlIlIlIIIlII",
    .laby_1_7_10 = "field_2154",
    .fabric_1_7_10 = "field_1039",
    .fabric_1_8_9 = "field_1039",
    .vanilla_1_7_10 = "d",
    .vanilla_1_8_9 = "d",
};

State state = State::Unknown;
jobject timer = nullptr;
jfieldID speed_fid = nullptr;
bool applied = false;

bool named(const std::string& name, const Names& names) {
    std::vector<const char*> candidates = name_candidates(names);

    return std::find(candidates.begin(), candidates.end(), name) != candidates.end();
}

jfieldID speed_field(JNIEnv* env, jclass cls) {
    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        if(field.sig == "F" && named(field.name, kTimerSpeed)) {
            return field.id;
        }
    }

    return nullptr;
}

void take_timer(JNIEnv* env, jobject value) {
    jclass cls = env->GetObjectClass(value);
    speed_fid = speed_field(env, cls);
    timer = speed_fid ? env->NewGlobalRef(value) : nullptr;
    env->DeleteLocalRef(cls);
}

bool ready(JNIEnv* env) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    jobject minecraft = Game::instance().minecraft();
    jclass cls = env->GetObjectClass(minecraft);

    for(const jni_util::FieldInfo& field : jni_util::fields_of(jni_util::jvmti(env), cls)) {
        jobject value = !timer && field.sig[0] == 'L' && named(field.name, kTimer) ? env->GetObjectField(minecraft, field.id) : nullptr;

        if(value) {
            take_timer(env, value);
            env->DeleteLocalRef(value);
        }
    }

    env->DeleteLocalRef(cls);
    state = timer ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Timer: speed field " << (timer ? "found" : "not found") << std::endl;

    return timer != nullptr;
}

float wanted_speed(JNIEnv* env, Module& module) {
    if(!module.setting("In Air")->bool_val) {
        return module.setting("Speed")->float_val;
    }

    jobject player = Game::instance().local_player(env);
    bool airborne = player && !player::on_ground(env, player);
    jni_util::drop(env, {player});

    return airborne ? module.setting("Speed")->float_val : 1.0f;
}

void update(JNIEnv* env, Module& module, bool) {
    bool active = module.enabled && Game::instance().minecraft() && ready(env);

    if(!active && !applied) {
        return;
    }

    env->SetFloatField(timer, speed_fid, active ? wanted_speed(env, module) : 1.0f);
    applied = active;
}
}
}
