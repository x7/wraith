#include "../module.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"

#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "No Use Delay";
    module.category = "Utility";
    module.description = "Finishes eating and drinking without waiting for the server";
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class State {
    Unknown,
    Ready,
    Unavailable
};

const char* kSkipSig = "(Ljava/lang/Object;)Z";

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass owner = nullptr;
jclass helper = nullptr;
bool gate = false;
std::string helper_name;
std::string finish_name;
bool active = false;

jboolean JNICALL native_skip(JNIEnv* env, jclass, jobject entity) {
    jobject player = active ? Game::instance().local_player(env) : nullptr;
    bool skip = player && env->IsSameObject(entity, player);
    jni_util::drop(env, {player});

    return skip ? JNI_TRUE : JNI_FALSE;
}

const class_patch::Instruction* finish_call(const std::vector<class_patch::Instruction>& code) {
    for(size_t idx = 0; idx + 4 < code.size(); idx++) {
        bool status = code[idx].op == 0x1B && code[idx + 1].op == 0x10 && code[idx + 2].op == 0xA0 && code[idx + 3].op == 0x2A;

        if(status && code[idx + 4].op == 0xB6 && code[idx + 4].desc == "()V") {
            return &code[idx + 4];
        }
    }

    return nullptr;
}

bool learn_finish(JNIEnv* env, jclass cls) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        std::vector<class_patch::Instruction> code = method.sig == "(B)V" && !(method.mods & jni_util::kNoBody) ? class_patch::live_code(patcher, cls, method.id)
                                                                                                             : std::vector<class_patch::Instruction>();
        const class_patch::Instruction* call = finish_call(code);
        jclass target = call ? jni_util::load_class(env, cls, call->owner) : nullptr;

        if(target) {
            owner = static_cast<jclass>(env->NewGlobalRef(target));
            finish_name = call->name;
            env->DeleteLocalRef(target);

            return true;
        }
    }

    return false;
}

bool find_finish(JNIEnv* env, jobject player) {
    jclass cls = env->GetObjectClass(player);
    bool found = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        found = learn_finish(env, current);

        return found;
    });
    env->DeleteLocalRef(cls);

    return found;
}

std::vector<unsigned char> patch_finish(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, finish_name, "()V", info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t skip_ref = pool.method_ref(pool.class_ref(helper_name), "skip", kSkipSig);
    std::vector<uint8_t> prefix = {
        0x2A,
        0xB8, static_cast<uint8_t>(skip_ref >> 8), static_cast<uint8_t>(skip_ref),
        0x99, 0x00, 0x04,
        0xB1,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, gate ? class_patch::gated(pool, helper_name, prefix) : prefix, 1);
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(redefined && helper && env->IsSameObject(redefined, owner)) {
        class_patch::hand_back(jvmti, patch_finish(data, static_cast<size_t>(length)), new_length, new_data);
    }
}

void ready(JNIEnv* env, jobject player) {
    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !find_finish(env, player)) {
        wraith_log << "[Wraith] No Use Delay: finish not found" << std::endl;

        return;
    }

    helper_name = jni_util::class_name(patcher, owner) + "$NoUseDelay";
    helper = class_patch::native_helper(env, owner, helper_name, {
        {"skip", kSkipSig, reinterpret_cast<void*>(native_skip)},
    });
    gate = class_patch::has_gate(env, helper);
    bool ok = helper && class_patch::retransform(env, patcher, owner);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] No Use Delay: patched " << helper_name << "." << finish_name << " ok=" << ok << std::endl;
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject player = (module.enabled || state == State::Unknown) && playing ? Game::instance().local_player(env) : nullptr;

    if(player && state == State::Unknown) {
        ready(env, player);
    }

    active = module.enabled && state == State::Ready;
    class_patch::set_gate(env, helper, active);

    if(active && player && player::use_count(env, player) <= 0) {
        player::clear_use(env, player);
    }

    jni_util::drop(env, {player});
}
}
}
