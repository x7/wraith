#include "../module.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "edge.h"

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

const char* kEdgeSig = "(Ljava/lang/Object;)Z";

edge::Sneak sneak;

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

bool looking_ok(JNIEnv* env, Module& module, jobject self) {
    return !module.setting("Looking Down")->bool_val || edge::looking_down(env, self);
}

bool edge_now(JNIEnv* env, jobject self, jobject world) {
    return world && player::on_ground(env, self) && edge::open_below(env, self, world, 0.0, 0.0, edge::Probe::Center);
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject self = (module.enabled || state == State::Unknown) && playing ? Game::instance().local_player(env) : nullptr;

    if(self && state == State::Unknown) {
        guard_ready(env, self);
    }

    jobject world = module.enabled && self ? player::world(env) : nullptr;
    Mode mode = static_cast<Mode>(module.setting("Mode")->mode_index);
    bool wanted = module.enabled && self && looking_ok(env, module, self);
    bool blatant = wanted && mode == Mode::Blatant && guard_ready(env, self);
    bool edge = wanted && edge_now(env, self, world);
    jni_util::drop(env, {world, self});

    guarding = blatant && edge;
    sneak.hold(env, edge && mode == Mode::Legit, false);
}
}
}
