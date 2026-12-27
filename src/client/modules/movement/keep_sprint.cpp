#include "../module.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"

#include <algorithm>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Keep Sprint";
    module.category = "Movement";
    module.description = "Keeps your sprint and speed when you hit entities";
    Setting slowdown = make_slider("Slowdown", 0.0f, 0.0f, 100.0f, 5.0f);
    slowdown.suffix = "%";
    module.settings.push_back(slowdown);
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class State {
    Unknown,
    Ready,
    Unavailable
};

constexpr double kVanillaKeep = 0.6;
constexpr size_t kStopReach = 16;
const char* kKeepSig = "()D";
const char* kStopSig = "(Ljava/lang/Object;Z)V";

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass attacker = nullptr;
jclass helper = nullptr;
jmethodID set_sprinting = nullptr;
std::string helper_name;
std::string attack_method;
std::string attack_sig;
bool active = false;
float slowdown = 0.0f;

jdouble JNICALL native_keep(JNIEnv*, jclass) {
    return active ? 1.0 - slowdown / 100.0 * (1.0 - kVanillaKeep) : kVanillaKeep;
}

void JNICALL native_stop_sprint(JNIEnv* env, jclass, jobject target, jboolean value) {
    jobject player = active ? Game::instance().local_player(env) : nullptr;
    bool skip = player && env->IsSameObject(target, player);
    jni_util::drop(env, {player});

    if(skip) {
        return;
    }

    env->CallVoidMethod(target, set_sprinting, value);
}

bool slows(const std::vector<class_patch::Instruction>& code, size_t i) {
    return code[i].op == 0x14 && code[i].number == kVanillaKeep && class_patch::consumer_of(code, i) == 0x6B;
}

std::vector<size_t> knockback_sites(const std::vector<class_patch::Instruction>& code) {
    std::vector<size_t> sites;

    for(size_t i = 0; i < code.size(); i++) {
        if(slows(code, i)) {
            sites.push_back(i);
        }
    }

    if(sites.size() != 2) {
        return {};
    }

    size_t end = std::min(code.size(), sites[1] + kStopReach);
    bool loads_false = false;

    for(size_t i = sites[1] + 1; i < end; i++) {
        loads_false = loads_false || code[i].op == 0x03;

        if(loads_false && code[i].op == 0xB6 && code[i].desc == "(Z)V") {
            sites.push_back(i);

            return sites;
        }
    }

    return {};
}

bool learn_site(JNIEnv* env, jclass cls, const std::string& method, const class_patch::Instruction& stop) {
    jclass owner = jni_util::load_class(env, cls, stop.owner);
    set_sprinting = jni_util::method_id(env, owner, stop.name.c_str(), stop.desc.c_str());
    jni_util::drop(env, {owner});

    if(!set_sprinting) {
        return false;
    }

    attacker = static_cast<jclass>(env->NewGlobalRef(cls));
    attack_method = method;

    return true;
}

bool learn_attack(JNIEnv* env, jclass cls) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        if(method.sig != attack_sig || (method.mods & jni_util::kNoBody)) {
            continue;
        }

        std::vector<class_patch::Instruction> code = class_patch::live_code(patcher, cls, method.id);
        std::vector<size_t> sites = knockback_sites(code);

        if(!sites.empty()) {
            return learn_site(env, cls, method.name, code[sites.back()]);
        }
    }

    return false;
}

bool find_attack(JNIEnv* env, jobject player) {
    jclass base = jni_util::base_class(env, player);
    attack_sig = "(L" + jni_util::class_name(patcher, base) + ";)V";
    jclass cls = env->GetObjectClass(player);
    bool found = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        found = learn_attack(env, current);

        return found;
    });
    jni_util::drop(env, {base, cls});

    return found;
}

bool define_helper(JNIEnv* env) {
    helper_name = jni_util::class_name(patcher, attacker) + "$KeepSprint";
    helper = class_patch::native_helper(env, attacker, helper_name, {
        {"keep", kKeepSig, reinterpret_cast<void*>(native_keep)},
        {"stop_sprint", kStopSig, reinterpret_cast<void*>(native_stop_sprint)},
    });

    return helper != nullptr;
}

std::vector<unsigned char> patch_attack(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, attack_method, attack_sig, info);

    if(!code_pos) {
        return {};
    }

    std::vector<class_patch::Instruction> code = class_patch::decode_method(data, info, code_pos);
    std::vector<size_t> sites = knockback_sites(code);

    if(sites.empty()) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t helper_ref = pool.class_ref(helper_name);
    uint16_t keep_ref = pool.method_ref(helper_ref, "keep", kKeepSig);
    uint16_t stop_ref = pool.method_ref(helper_ref, "stop_sprint", kStopSig);
    std::vector<unsigned char> result = pool.extend(data, length, info);
    size_t base = code_pos + 14 + pool.pool_size();

    for(size_t idx : sites) {
        bool stop = idx == sites.back();
        class_patch::put_instruction(result, base + code[idx].pc, 0xB8, stop ? stop_ref : keep_ref);
    }

    return result;
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!redefined || !helper || !env->IsSameObject(redefined, attacker)) {
        return;
    }

    class_patch::hand_back(jvmti, patch_attack(data, static_cast<size_t>(length)), new_length, new_data);
}

bool ready(JNIEnv* env, jobject player) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !find_attack(env, player) || !define_helper(env)) {
        wraith_log << "[Wraith] Keep Sprint: attack not found" << std::endl;

        return false;
    }

    bool ok = class_patch::retransform(env, patcher, attacker);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Keep Sprint: patched " << jni_util::class_name(patcher, attacker) << "." << attack_method << " ok=" << ok << std::endl;

    return ok;
}

void update(JNIEnv* env, Module& module, bool) {
    jobject player = state == State::Unknown ? Game::instance().local_player(env) : nullptr;

    if(player) {
        ready(env, player);
    }

    active = module.enabled && state == State::Ready;
    slowdown = module.setting("Slowdown")->float_val;
    jni_util::drop(env, {player});
}
}
}
