#include "attack.h"
#include "../core/log.h"
#include "class_patch.h"
#include "game.h"
#include "jni_util.h"

#include <algorithm>
#include <string>
#include <vector>

namespace wraith::attack {
namespace {
enum class State {
    Unknown,
    Ready,
    Unavailable
};

const char* kAttackSig = "(Ljava/lang/Object;)Z";

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass controller = nullptr;
jclass helper = nullptr;
bool gate = false;
std::string helper_name;
std::string attack_name;
std::string attack_sig;
std::string attack_desc;
unsigned users = 0;
Filter filter = nullptr;
Filter takeover = nullptr;
std::vector<Listener> listeners;
jmethodID attack_mid = nullptr;
jfieldID controller_fid = nullptr;
bool forced = false;

jboolean JNICALL native_attack(JNIEnv* env, jclass, jobject target) {
    bool skip = !forced && filter && filter(env, target);
    bool taken = !forced && !skip && target && takeover && replays() && takeover(env, target);
    skip = skip || taken;

    for(Listener listener : skip || !target ? std::vector<Listener>() : listeners) {
        listener(env, target);
    }

    return skip ? JNI_TRUE : JNI_FALSE;
}

bool attacks(const std::vector<class_patch::Instruction>& code) {
    return std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0xB6 && ins.prev == 0x2C && ins.desc == attack_desc;
    });
}

bool find_attack(JNIEnv* env, jobject self) {
    jclass cls = env->GetObjectClass(self);
    std::vector<std::string> chain = jni_util::class_chain(env, cls);
    env->DeleteLocalRef(cls);

    if(chain.size() < 3) {
        return false;
    }

    attack_desc = "(L" + chain.back() + ";)V";
    attack_sig = "(L" + chain[chain.size() - 3] + ";L" + chain.back() + ";)V";
    class_patch::FoundMethod found = class_patch::find_minecraft_method(env, patcher, attack_sig, attacks);

    if(!found.cls) {
        return false;
    }

    controller = static_cast<jclass>(env->NewGlobalRef(found.cls));
    attack_name = found.name;
    attack_mid = jni_util::method_id(env, controller, attack_name.c_str(), attack_sig.c_str());
    jclass game_cls = env->GetObjectClass(Game::instance().minecraft());
    controller_fid = jni_util::field_of_type(env, game_cls, "L" + jni_util::class_name(patcher, controller) + ";");
    env->DeleteLocalRef(game_cls);
    env->DeleteLocalRef(found.cls);

    return true;
}

std::vector<unsigned char> guard_attack(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, attack_name, attack_sig, info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t attack_ref = pool.method_ref(pool.class_ref(helper_name), "attack", kAttackSig);
    std::vector<uint8_t> prefix = {
        0x2C,
        0xB8, static_cast<uint8_t>(attack_ref >> 8), static_cast<uint8_t>(attack_ref),
        0x99, 0x00, 0x04,
        0xB1,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, gate ? class_patch::gated(pool, helper_name, prefix) : prefix, 1);
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(redefined && helper && env->IsSameObject(redefined, controller)) {
        class_patch::hand_back(jvmti, guard_attack(data, static_cast<size_t>(length)), new_length, new_data);
    }
}
}

bool ready(JNIEnv* env, jobject player) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !find_attack(env, player)) {
        wraith_log << "[Wraith] Attack hook: attack not found" << std::endl;

        return false;
    }

    helper_name = jni_util::class_name(patcher, controller) + "$Attack";
    helper = class_patch::native_helper(env, controller, helper_name, {
        {"attack", kAttackSig, reinterpret_cast<void*>(native_attack)},
    });
    gate = class_patch::has_gate(env, helper);
    bool ok = helper && class_patch::retransform(env, patcher, controller);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Attack hook: patched " << helper_name << "." << attack_name << " ok=" << ok << " replay=" << (controller_fid != nullptr) << std::endl;

    return ok;
}

void use(JNIEnv* env, unsigned owner, bool on) {
    users = on ? users | owner : users & ~owner;
    class_patch::set_gate(env, helper, users != 0);
}

void set_filter(Filter fn) {
    filter = fn;
}

void set_takeover(Filter fn) {
    takeover = fn;
}

void perform(JNIEnv* env, jobject target) {
    jobject self = replays() ? Game::instance().local_player(env) : nullptr;
    jobject control = self ? env->GetObjectField(Game::instance().minecraft(), controller_fid) : nullptr;

    if(control) {
        forced = true;
        env->CallVoidMethod(control, attack_mid, self, target);
        forced = false;
        jni_util::clear(env);
    }

    jni_util::drop(env, {self, control});
}

bool replays() {
    return attack_mid && controller_fid;
}

void listen(Listener listener) {
    if(std::find(listeners.begin(), listeners.end(), listener) == listeners.end()) {
        listeners.push_back(listener);
    }
}
}
