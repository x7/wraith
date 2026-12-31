#include "edge.h"
#include "../../core/log.h"
#include "../../input/input.h"
#include "../../jni/class_patch.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <algorithm>
#include <string>

namespace wraith::edge {
namespace {
constexpr float kDownPitch = 60.0f;
constexpr double kProbe = 0.05;
constexpr double kGap = 0.01;

bool resolved = false;
jclass box_class = nullptr;
jmethodID box_ctor = nullptr;
jmethodID colliding = nullptr;
jmethodID is_empty = nullptr;

bool adds_boxes(const std::vector<class_patch::Instruction>& code, const std::string& tail) {
    return std::any_of(code.begin(), code.end(), [&](const class_patch::Instruction& ins) {
        return ins.op >= 0xB6 && ins.op <= 0xB9 && ins.desc.size() > tail.size() && ins.desc.compare(ins.desc.size() - tail.size(), tail.size(), tail) == 0;
    });
}

jmethodID collision_in(jvmtiEnv* jvmti, jclass cls, const std::string& sig, const std::string& tail) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jvmti, cls)) {
        bool shaped = method.sig == sig && !(method.mods & jni_util::kNoBody);

        if(shaped && adds_boxes(class_patch::live_code(jvmti, cls, method.id), tail)) {
            return method.id;
        }
    }

    return nullptr;
}

jmethodID collision_method(JNIEnv* env, jobject world, const std::string& sig, const std::string& tail) {
    jclass cls = env->GetObjectClass(world);
    jmethodID found = nullptr;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        found = collision_in(jni_util::jvmti(env), current, sig, tail);

        return found != nullptr;
    });
    env->DeleteLocalRef(cls);

    return found;
}

void resolve(JNIEnv* env, jobject self, jobject world) {
    resolved = true;
    jobject box = player::box_of(env, self);
    jclass cls = box ? env->GetObjectClass(box) : nullptr;
    jclass self_cls = env->GetObjectClass(self);
    jclass list = env->FindClass("java/util/List");

    if(cls) {
        std::string entity = jni_util::class_chain(env, self_cls).back();
        std::string aabb = jni_util::class_name(jni_util::jvmti(env), cls);
        std::string sig = "(L" + entity + ";L" + aabb + ";)Ljava/util/List;";
        std::string tail = "L" + aabb + ";Ljava/util/List;L" + entity + ";)V";
        box_class = static_cast<jclass>(env->NewGlobalRef(cls));
        box_ctor = env->GetMethodID(cls, "<init>", "(DDDDDD)V");
        colliding = collision_method(env, world, sig, tail);
        is_empty = list ? env->GetMethodID(list, "isEmpty", "()Z") : nullptr;
    }

    jni_util::clear(env);
    jni_util::drop(env, {list, self_cls, cls, box});
    wraith_log << "[Wraith] Edge check: box=" << (box_ctor != nullptr) << " collisions=" << (colliding != nullptr) << std::endl;
}
}

bool ready(JNIEnv* env, jobject self, jobject world) {
    if(world && !resolved) {
        resolve(env, self, world);
    }

    return world && colliding && box_ctor && is_empty;
}

Space space(JNIEnv* env, jobject self, jobject world, const double min[3], const double max[3]) {
    if(!ready(env, self, world)) {
        return Space::Unknown;
    }

    jobject probe = env->NewObject(box_class, box_ctor, min[0], min[1], min[2], max[0], max[1], max[2]);
    jobject hits = probe ? env->CallObjectMethod(world, colliding, self, probe) : nullptr;
    bool open = hits && env->CallBooleanMethod(hits, is_empty);
    bool known = hits != nullptr;
    jni_util::drop(env, {hits, probe});

    if(jni_util::clear(env) || !known) {
        return Space::Unknown;
    }

    return open ? Space::Open : Space::Filled;
}

bool open_below(JNIEnv* env, jobject self, jobject world, double dx, double dz, Probe shape) {
    double min[3] = {};
    double max[3] = {};

    if(!ready(env, self, world) || !player::bounds(env, self, min, max)) {
        return false;
    }

    double cx = (min[0] + max[0]) * 0.5 + dx;
    double cz = (min[2] + max[2]) * 0.5 + dz;
    double hx = shape == Probe::Footprint ? (max[0] - min[0]) * 0.5 : kProbe;
    double hz = shape == Probe::Footprint ? (max[2] - min[2]) * 0.5 : kProbe;
    const double lo[3] = {cx - hx, min[1] - 1.0, cz - hz};
    const double hi[3] = {cx + hx, min[1] - kGap, cz + hz};

    return space(env, self, world, lo, hi) == Space::Open;
}

bool solid(JNIEnv* env, jobject self, jobject world, const int cell[3]) {
    double lo[3];
    double hi[3];

    for(int k = 0; k < 3; k++) {
        lo[k] = cell[k] + kGap;
        hi[k] = cell[k] + 1.0 - kGap;
    }

    return space(env, self, world, lo, hi) == Space::Filled;
}

bool looking_down(JNIEnv* env, jobject self) {
    float yaw = 0.0f;
    float pitch = 0.0f;

    return player::view_angles(env, self, 1.0f, yaw, pitch) && pitch >= kDownPitch;
}

void Sneak::hold(JNIEnv* env, bool down, bool force_up) {
    Input& input = Input::instance();
    jobject key = input.keybind("key.sneak");

    if(!key) {
        return;
    }

    if(down || force_up) {
        input.set_keybind_down(env, key, down);
        holding = true;
        return;
    }

    if(holding) {
        input.release_keybind(env, "key.sneak");
    }

    holding = false;
}
}
