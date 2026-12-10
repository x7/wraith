#include "../module.h"
#include "../../core/log.h"
#include "../../input/input.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <algorithm>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Safe Walk";
    module.category = "Movement";
    module.description = "Stops you walking off block edges";
    module.settings.push_back(make_mode("Mode", {"Legit", "Blatant"}));
    module.settings.push_back(make_toggle("Looking Down", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class Mode {
    Legit,
    Blatant
};

enum class State {
    Unknown,
    Ready,
    Unavailable
};

constexpr float kDownPitch = 60.0f;
constexpr double kProbe = 0.05;
constexpr double kGap = 0.01;
const char* kEdgeSig = "(Ljava/lang/Object;)Z";

bool resolved = false;
jclass box_class = nullptr;
jmethodID box_ctor = nullptr;
jmethodID colliding = nullptr;
jmethodID is_empty = nullptr;
bool holding_sneak = false;

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass mover = nullptr;
jclass helper = nullptr;
jmethodID sneaking_mid = nullptr;
std::string helper_name;
std::string move_name;
bool guarding = false;

jboolean JNICALL native_edge(JNIEnv* env, jclass, jobject entity) {
    jboolean sneaking = env->CallBooleanMethod(entity, sneaking_mid);

    if(sneaking || !guarding) {
        return sneaking;
    }

    jobject player = Game::instance().local_player(env);
    bool self = player && env->IsSameObject(entity, player);
    jni_util::drop(env, {player});

    return self ? JNI_TRUE : JNI_FALSE;
}

size_t edge_check(const std::vector<class_patch::Instruction>& code) {
    for(size_t idx = 0; idx + 3 < code.size(); idx++) {
        bool sneak = code[idx].op == 0xB6 && code[idx].desc == "()Z" && code[idx + 1].op == 0x99;

        if(sneak && code[idx + 2].op == 0x2A && code[idx + 3].op == 0xC1) {
            return idx;
        }
    }

    return code.size();
}

bool learn_move(JNIEnv* env, jclass cls) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        std::vector<class_patch::Instruction> code = method.sig == "(DDD)V" && !(method.mods & jni_util::kNoBody) ? class_patch::live_code(patcher, cls, method.id)
                                                                                                              : std::vector<class_patch::Instruction>();
        size_t at = edge_check(code);
        jclass owner = at < code.size() ? jni_util::load_class(env, cls, code[at].owner) : nullptr;
        sneaking_mid = owner ? jni_util::method_id(env, owner, code[at].name.c_str(), "()Z") : nullptr;
        jni_util::drop(env, {owner});

        if(sneaking_mid) {
            mover = static_cast<jclass>(env->NewGlobalRef(cls));
            move_name = method.name;

            return true;
        }
    }

    return false;
}

bool find_move(JNIEnv* env, jobject player) {
    jclass cls = env->GetObjectClass(player);
    bool found = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        found = learn_move(env, current);

        return found;
    });
    env->DeleteLocalRef(cls);

    return found;
}

std::vector<unsigned char> patch_move(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, move_name, "(DDD)V", info);

    if(!code_pos) {
        return {};
    }

    std::vector<class_patch::Instruction> code = class_patch::decode_method(data, info, code_pos);
    size_t at = edge_check(code);

    if(at == code.size()) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t edge_ref = pool.method_ref(pool.class_ref(helper_name), "edge", kEdgeSig);
    std::vector<unsigned char> result = pool.extend(data, length, info);
    class_patch::put_instruction(result, code_pos + 14 + pool.pool_size() + code[at].pc, 0xB8, edge_ref);

    return result;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(redefined && helper && env->IsSameObject(redefined, mover)) {
        class_patch::hand_back(jvmti, patch_move(data, static_cast<size_t>(length)), new_length, new_data);
    }
}

bool guard_ready(JNIEnv* env, jobject player) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !find_move(env, player)) {
        wraith_log << "[Wraith] Safe Walk: edge check not found" << std::endl;

        return false;
    }

    helper_name = jni_util::class_name(patcher, mover) + "$SafeWalk";
    helper = class_patch::native_helper(env, mover, helper_name, {
        {"edge", kEdgeSig, reinterpret_cast<void*>(native_edge)},
    });
    bool ok = helper && class_patch::retransform(env, patcher, mover);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Safe Walk: patched " << helper_name << "." << move_name << " ok=" << ok << std::endl;

    return ok;
}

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
    wraith_log << "[Wraith] Safe Walk: box=" << (box_ctor != nullptr) << " collisions=" << (colliding != nullptr) << std::endl;
}

bool at_edge(JNIEnv* env, jobject self, jobject world) {
    double min[3] = {};
    double max[3] = {};

    if(!player::bounds(env, self, min, max)) {
        return false;
    }

    double cx = (min[0] + max[0]) * 0.5;
    double cz = (min[2] + max[2]) * 0.5;
    jobject probe = env->NewObject(box_class, box_ctor, cx - kProbe, min[1] - 1.0, cz - kProbe, cx + kProbe, min[1] - kGap, cz + kProbe);
    jobject hits = probe ? env->CallObjectMethod(world, colliding, self, probe) : nullptr;
    bool edge = hits && env->CallBooleanMethod(hits, is_empty);
    jni_util::drop(env, {hits, probe});

    return !jni_util::clear(env) && edge;
}

bool looking_ok(JNIEnv* env, Module& module, jobject self) {
    float yaw = 0.0f;
    float pitch = 0.0f;

    return !module.setting("Looking Down")->bool_val || (player::view_angles(env, self, 1.0f, yaw, pitch) && pitch >= kDownPitch);
}

bool edge_now(JNIEnv* env, jobject self, jobject world) {
    if(world && !resolved) {
        resolve(env, self, world);
    }

    return world && colliding && box_ctor && is_empty && player::on_ground(env, self) && at_edge(env, self, world);
}

void set_sneak(JNIEnv* env, bool sneak) {
    Input& input = Input::instance();
    jobject key = input.keybind("key.sneak");

    if(!key) {
        return;
    }

    if(sneak) {
        input.set_keybind_down(env, key, true);
    }

    if(!sneak && holding_sneak) {
        input.release_keybind(env, "key.sneak");
    }

    holding_sneak = sneak;
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject self = module.enabled && playing ? Game::instance().local_player(env) : nullptr;
    jobject world = self ? player::world(env) : nullptr;
    Mode mode = static_cast<Mode>(module.setting("Mode")->mode_index);
    bool wanted = self && looking_ok(env, module, self);
    bool blatant = wanted && mode == Mode::Blatant && guard_ready(env, self);
    bool edge = wanted && edge_now(env, self, world);
    jni_util::drop(env, {world, self});

    guarding = blatant && edge;
    set_sneak(env, edge && mode == Mode::Legit);
}
}
}
