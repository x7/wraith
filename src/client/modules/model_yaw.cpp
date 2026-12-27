#include "model_yaw.h"
#include "rotation.h"
#include "../core/log.h"
#include "../jni/class_patch.h"
#include "../jni/game.h"
#include "../jni/jni_util.h"
#include "../jni/player.h"
#include "../jni/world_render.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>

namespace wraith::model_yaw {
namespace {
using Clock = std::chrono::steady_clock;
using Code = std::vector<class_patch::Instruction>;

constexpr int kFields = 4;
constexpr float kMaxStep = 0.05f;
constexpr float kRest = 0.05f;

bool learned = false;
bool applied = false;
jfieldID fids[kFields] = {};
float saved[kFields] = {};
float turn = 0.0f;
float shown = 0.0f;
rotation::Spring spring;
Clock::time_point hold_until;
Clock::time_point last;

bool float_copy(const Code& code, size_t idx) {
    return code[idx].op == 0xB4 && code[idx].desc == "F" && code[idx + 1].op == 0xB5 && code[idx + 1].desc == "F";
}

bool yaw_copy(const Code& code, size_t idx, const player::Rotations& rot) {
    bool copy = idx >= 8 && float_copy(code, idx) && float_copy(code, idx - 4) && float_copy(code, idx - 8);

    return copy && code[idx].name == rot.names[player::Yaw] && code[idx + 1].name == rot.names[player::PrevYaw];
}

bool take(JNIEnv* env, jclass cls, const Code& code, size_t idx) {
    const size_t at[kFields] = {idx - 8, idx - 7, idx - 4, idx - 3};

    for(int i = 0; i < kFields; i++) {
        fids[i] = jni_util::field_id(env, cls, code[at[i]].name.c_str(), "F");
    }

    return fids[0] && fids[1] && fids[2] && fids[3];
}

bool learn_in(JNIEnv* env, jclass cls, const player::Rotations& rot) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), cls)) {
        Code code = class_patch::live_code(jni_util::jvmti(env), cls, method.id);

        for(size_t idx = 8; idx + 1 < code.size(); idx++) {
            if(yaw_copy(code, idx, rot)) {
                return take(env, cls, code, idx);
            }
        }
    }

    return false;
}

bool ready(JNIEnv* env, jobject self) {
    const player::Rotations* rot = learned ? nullptr : player::rotations(env, self);

    if(!rot) {
        return fids[0] != nullptr;
    }

    learned = true;
    jclass cls = env->GetObjectClass(self);
    bool found = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        found = learn_in(env, current, *rot);
        return found;
    });
    jni_util::clear(env);
    env->DeleteLocalRef(cls);
    wraith_log << "[Wraith] Model yaw: ok=" << found << std::endl;

    return found;
}

float step() {
    Clock::time_point now = Clock::now();
    float dt = std::min(std::chrono::duration<float>(now - last).count(), kMaxStep);
    float target = now < hold_until ? turn : 0.0f;
    last = now;
    shown += rotation::glide(spring, target - shown, 100.0f, dt, rotation::kPlace);

    return shown;
}

bool moving() {
    return Clock::now() < hold_until || std::fabs(shown) > kRest;
}

void apply(JNIEnv* env) {
    jobject self = !applied && moving() ? Game::instance().local_player(env) : nullptr;

    if(!self || !ready(env, self)) {
        jni_util::drop(env, {self});
        return;
    }

    float now = step();

    for(int i = 0; i < kFields; i++) {
        saved[i] = env->GetFloatField(self, fids[i]);
        env->SetFloatField(self, fids[i], saved[i] + now);
    }

    applied = true;
    jni_util::drop(env, {self});
}
}

void show(JNIEnv* env, float degrees, int hold_ms) {
    Clock::time_point now = Clock::now();

    if(!moving()) {
        last = now;
        shown = 0.0f;
        spring.vel = 0.0f;
    }

    turn = degrees;
    hold_until = now + std::chrono::milliseconds(hold_ms);
    world_render::frame_start(env, apply);
}

jfieldID body_field(JNIEnv* env, jobject self) {
    return ready(env, self) ? fids[0] : nullptr;
}

void end_frame(JNIEnv* env) {
    jobject self = applied ? Game::instance().local_player(env) : nullptr;

    for(int i = 0; i < kFields && self; i++) {
        env->SetFloatField(self, fids[i], saved[i]);
    }

    applied = false;
    jni_util::drop(env, {self});
}
}
