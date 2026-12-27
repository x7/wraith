#include "swing.h"
#include "../core/log.h"
#include "class_patch.h"
#include "jni_util.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace wraith::swing {
namespace {
enum class State {
    Unknown,
    Ready,
    Unavailable
};

const char* kCheckSig = "(Ljava/lang/Object;)Z";

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass helper = nullptr;
bool gate = false;
std::string helper_name;
jclass swinger = nullptr;
jclass swing_super = nullptr;
jmethodID super_swing = nullptr;
jmethodID swing_mid = nullptr;
std::string swing_name;
std::vector<std::pair<int, Check>> checks;
unsigned users = 0;
bool forced = false;

Choice choose(JNIEnv* env, jobject self) {
    for(const auto& entry : checks) {
        Choice choice = entry.second(env, self);

        if(choice != Choice::Send) {
            return choice;
        }
    }

    return Choice::Send;
}

jboolean JNICALL native_swing(JNIEnv* env, jclass, jobject self) {
    Choice choice = forced ? Choice::Send : choose(env, self);

    if(choice == Choice::Fake && super_swing) {
        env->CallNonvirtualVoidMethod(self, swing_super, super_swing);
        jni_util::clear(env);
    }

    return choice == Choice::Send ? JNI_FALSE : JNI_TRUE;
}

bool swing_shaped(const std::vector<class_patch::Instruction>& code, const std::string& name) {
    bool supers = code.size() > 2 && code[0].op == 0x2A && code[1].op == 0xB7 && code[1].name == name && code[1].desc == "()V";
    bool sends = std::any_of(code.begin(), code.end(), [](const class_patch::Instruction& ins) {
        return ins.op == 0xB7 && ins.name == "<init>" && ins.desc == "()V" && ins.next == 0xB6;
    });

    return supers && sends;
}

bool adopt_swing(JNIEnv* env, jclass cls, const std::string& name, const class_patch::Instruction& parent) {
    jclass super_class = jni_util::load_class(env, cls, parent.owner);
    super_swing = jni_util::method_id(env, super_class, name.c_str(), "()V");
    swing_super = super_swing ? static_cast<jclass>(env->NewGlobalRef(super_class)) : nullptr;
    swinger = super_swing ? static_cast<jclass>(env->NewGlobalRef(cls)) : nullptr;
    swing_mid = swinger ? jni_util::method_id(env, swinger, name.c_str(), "()V") : nullptr;
    swing_name = name;
    jni_util::drop(env, {super_class});

    return swinger != nullptr;
}

bool learn_swing(JNIEnv* env, jclass cls) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        bool shaped = method.sig == "()V" && !(method.mods & jni_util::kNoBody);
        std::vector<class_patch::Instruction> code = shaped ? class_patch::live_code(patcher, cls, method.id) : std::vector<class_patch::Instruction>();

        if(swing_shaped(code, method.name)) {
            return adopt_swing(env, cls, method.name, code[1]);
        }
    }

    return false;
}

bool find_swing(JNIEnv* env, jobject self) {
    jclass cls = env->GetObjectClass(self);
    bool found = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        found = learn_swing(env, current);

        return found;
    });
    env->DeleteLocalRef(cls);

    return found;
}

std::vector<unsigned char> guard_swing(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, swing_name, "()V", info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t check_ref = pool.method_ref(pool.class_ref(helper_name), "swing", kCheckSig);
    std::vector<uint8_t> prefix = {
        0x2A,
        0xB8, static_cast<uint8_t>(check_ref >> 8), static_cast<uint8_t>(check_ref),
        0x99, 0x00, 0x04,
        0xB1,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, gate ? class_patch::gated(pool, helper_name, prefix) : prefix, 1);
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(redefined && helper && swinger && env->IsSameObject(redefined, swinger)) {
        class_patch::hand_back(jvmti, guard_swing(data, static_cast<size_t>(length)), new_length, new_data);
    }
}
}

bool ready(JNIEnv* env, jobject self) {
    if(state != State::Unknown) {
        return state == State::Ready;
    }

    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !find_swing(env, self)) {
        wraith_log << "[Wraith] Swing hook: swing not found" << std::endl;

        return false;
    }

    helper_name = jni_util::class_name(patcher, swinger) + "$Swing";
    helper = class_patch::native_helper(env, swinger, helper_name, {
        {"swing", kCheckSig, reinterpret_cast<void*>(native_swing)},
    });
    gate = class_patch::has_gate(env, helper);
    bool ok = helper && class_patch::retransform(env, patcher, swinger);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Swing hook: patched " << helper_name << "." << swing_name << " ok=" << ok << std::endl;

    return ok;
}

void use(JNIEnv* env, unsigned owner, bool on) {
    users = on ? users | owner : users & ~owner;
    class_patch::set_gate(env, helper, users != 0);
}

void add_check(Check check, int order) {
    bool known = std::any_of(checks.begin(), checks.end(), [&](const std::pair<int, Check>& entry) {
        return entry.second == check;
    });

    if(known) {
        return;
    }

    checks.emplace_back(order, check);
    std::sort(checks.begin(), checks.end(), [](const std::pair<int, Check>& a, const std::pair<int, Check>& b) {
        return a.first < b.first;
    });
}

void send(JNIEnv* env, jobject self) {
    if(!swing_mid) {
        return;
    }

    forced = true;
    env->CallVoidMethod(self, swing_mid);
    forced = false;
    jni_util::clear(env);
}
}
