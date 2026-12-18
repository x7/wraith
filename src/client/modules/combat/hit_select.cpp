#include "../module.h"
#include "../../core/log.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../utility/anti_bot.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool);

Module create() {
    Module module;
    module.name = "Hit Select";
    module.category = "Combat";
    module.description = "Drops wasted hits so you keep your sprint and speed in fights";
    module.settings.push_back(make_mode("Mode", {"Active", "Pause"}));
    Setting pause = make_slider("Pause", 600.0f, 100.0f, 1500.0f, 50.0f);
    pause.suffix = "ms";
    pause.visible_if = "Mode";
    pause.visible_mode = 1;
    Setting chance = make_slider("Chance", 100.0f, 0.0f, 100.0f, 5.0f);
    chance.suffix = "%";
    module.settings.push_back(pause);
    module.settings.push_back(chance);
    module.settings.push_back(make_toggle("Fake Swing", true));
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class State {
    Unknown,
    Ready,
    Unavailable
};

enum class Mode {
    Active,
    Pause
};

enum class Pending {
    None,
    Allow,
    Skip
};

using Clock = std::chrono::steady_clock;

constexpr int kHittableHurtTime = 1;
constexpr long kInvulnerableMs = 500;
constexpr long kPendingMs = 50;
const char* kCheckSig = "(Ljava/lang/Object;)Z";

State state = State::Unknown;
jvmtiEnv* patcher = nullptr;
jclass controller = nullptr;
jclass helper = nullptr;
bool gate = false;
std::string helper_name;
std::string attack_name;
std::string attack_sig;
std::string attack_desc;
jclass swinger = nullptr;
jclass swing_super = nullptr;
jmethodID super_swing = nullptr;
std::string swing_name;
bool active = false;
bool fake_swing = true;
Pending pending = Pending::None;
Clock::time_point pending_at;
Mode mode = Mode::Active;
long pause_ms = 600;
float chance = 100.0f;
Clock::time_point last_hit;
jweak last_target = nullptr;

long ms_since(Clock::time_point then) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - then).count();
}

bool paused(JNIEnv* env, long since) {
    jobject self = Game::instance().local_player(env);
    bool hurt = self && player::hurt_time(env, self) > 0;
    jni_util::drop(env, {self});

    return !hurt && since < pause_ms;
}

bool should_skip(JNIEnv* env, jobject target) {
    bool bot = player::kind_of(env, target) != player::Kind::Player || anti_bot::is_bot(env, target);

    if(bot || random_between(0.0f, 100.0f) >= chance) {
        return false;
    }

    long since = ms_since(last_hit);
    bool same = last_target && env->IsSameObject(last_target, target);
    bool hurt = player::hurt_time(env, target) > kHittableHurtTime;

    if(since < kInvulnerableMs && (same || hurt)) {
        return true;
    }

    return mode == Mode::Pause && paused(env, since);
}

void remember(JNIEnv* env, jobject target) {
    if(last_target) {
        env->DeleteWeakGlobalRef(last_target);
    }

    last_target = env->NewWeakGlobalRef(target);
    last_hit = Clock::now();
}

bool decide(JNIEnv* env, jobject target) {
    bool skip = should_skip(env, target);

    if(!skip) {
        remember(env, target);
    }

    return skip;
}

jobject looked_at(JNIEnv* env, Hit& hit) {
    Game& game = Game::instance();
    jobject over = game.mouse_over(env);
    hit = over ? game.hit_of(env, over) : Hit::Miss;
    jobject entity = hit == Hit::Entity ? game.hit_entity(env, over) : nullptr;
    jni_util::drop(env, {over});

    return entity;
}

bool skip_swing(JNIEnv* env, jobject target, Hit hit) {
    if(target) {
        return decide(env, target);
    }

    return hit == Hit::Miss;
}

jboolean JNICALL native_skip(JNIEnv* env, jclass, jobject target) {
    bool decided = pending != Pending::None && ms_since(pending_at) < kPendingMs;
    bool skip = decided ? pending == Pending::Skip : active && target && decide(env, target);
    pending = Pending::None;

    return skip ? JNI_TRUE : JNI_FALSE;
}

jboolean JNICALL native_swing(JNIEnv* env, jclass, jobject self) {
    if(!active) {
        return JNI_FALSE;
    }

    Hit hit = Hit::Miss;
    jobject target = looked_at(env, hit);
    bool skip = skip_swing(env, target, hit);
    pending = target ? (skip ? Pending::Skip : Pending::Allow) : Pending::None;
    pending_at = Clock::now();
    jni_util::drop(env, {target});

    if(skip && fake_swing && super_swing) {
        env->CallNonvirtualVoidMethod(self, swing_super, super_swing);
        jni_util::clear(env);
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
    env->DeleteLocalRef(found.cls);

    return true;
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

std::vector<unsigned char> guard(const unsigned char* data, size_t length, const std::string& method, const std::string& sig, const char* check, uint8_t load) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, method, sig, info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t check_ref = pool.method_ref(pool.class_ref(helper_name), check, kCheckSig);
    std::vector<uint8_t> prefix = {
        load,
        0xB8, static_cast<uint8_t>(check_ref >> 8), static_cast<uint8_t>(check_ref),
        0x99, 0x00, 0x04,
        0xB1,
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, gate ? class_patch::gated(pool, helper_name, prefix) : prefix, 1);
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(!redefined || !helper) {
        return;
    }

    if(env->IsSameObject(redefined, controller)) {
        class_patch::hand_back(jvmti, guard(data, static_cast<size_t>(length), attack_name, attack_sig, "skip", 0x2C), new_length, new_data);
    }

    if(swinger && env->IsSameObject(redefined, swinger)) {
        class_patch::hand_back(jvmti, guard(data, static_cast<size_t>(length), swing_name, "()V", "swing", 0x2A), new_length, new_data);
    }
}

void ready(JNIEnv* env, jobject self) {
    state = State::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !find_attack(env, self)) {
        wraith_log << "[Wraith] Hit Select: attack not found" << std::endl;

        return;
    }

    helper_name = jni_util::class_name(patcher, controller) + "$HitSelect";
    helper = class_patch::native_helper(env, controller, helper_name, {
        {"skip", kCheckSig, reinterpret_cast<void*>(native_skip)},
        {"swing", kCheckSig, reinterpret_cast<void*>(native_swing)},
    });
    gate = class_patch::has_gate(env, helper);
    bool ok = helper && class_patch::retransform(env, patcher, controller);
    bool swing = ok && find_swing(env, self) && class_patch::retransform(env, patcher, swinger);
    state = ok ? State::Ready : State::Unavailable;
    wraith_log << "[Wraith] Hit Select: patched " << helper_name << "." << attack_name << " swing=" << swing << " ok=" << ok << std::endl;
}

void update(JNIEnv* env, Module& module, bool) {
    jobject self = state == State::Unknown ? Game::instance().local_player(env) : nullptr;

    if(self) {
        ready(env, self);
    }

    mode = static_cast<Mode>(module.setting("Mode")->mode_index);
    pause_ms = static_cast<long>(module.setting("Pause")->float_val);
    chance = module.setting("Chance")->float_val;
    fake_swing = module.setting("Fake Swing")->bool_val;
    active = module.enabled && state == State::Ready;
    class_patch::set_gate(env, helper, active);
    jni_util::drop(env, {self});
}
}
}
