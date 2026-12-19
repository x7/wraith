#include "../module.h"
#include "../../core/log.h"
#include "../../jni/attack.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"
#include "../utility/anti_bot.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Hit Select";
    module.category = "Combat";
    module.description = "Holds your opening hit so you counter after they swing";
    module.settings.push_back(make_mode("Mode", {"Counter", "Pause"}));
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
    Counter,
    Pause
};

using Clock = std::chrono::steady_clock;

constexpr int kMaxHurtTime = 10;
constexpr double kCloseRange = 2.5;
constexpr double kApproachAngle = 60.0;
constexpr double kDegrees = 180.0 / 3.14159265358979323846;
constexpr long kPendingMs = 50;
const char* kCheckSig = "(Ljava/lang/Object;)Z";

State state = State::Unknown;
bool active = false;
Mode mode = Mode::Counter;
long pause_ms = 600;
float chance = 100.0f;
Clock::time_point last_hit;
jweak hurt_body = nullptr;
jvmtiEnv* patcher = nullptr;
jclass helper = nullptr;
bool gate = false;
std::string helper_name;
jclass swinger = nullptr;
jclass swing_super = nullptr;
jmethodID super_swing = nullptr;
std::string swing_name;
bool fake_swing = true;
bool pending = false;
bool pending_skip = false;
Clock::time_point pending_at;

long ms_since(Clock::time_point then) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - then).count();
}

bool been_hurt(JNIEnv* env, jobject self) {
    return hurt_body && env->IsSameObject(hurt_body, self);
}

void note_hurt(JNIEnv* env, jobject self) {
    if(player::hurt_time(env, self) <= 0 || been_hurt(env, self)) {
        return;
    }

    if(hurt_body) {
        env->DeleteWeakGlobalRef(hurt_body);
    }

    hurt_body = env->NewWeakGlobalRef(self);
}

bool moving_towards(JNIEnv* env, jobject source, jobject target) {
    double now[3];
    double last[3];
    double goal[3];
    bool known = world_render::position(env, source, 1.0f, now) && world_render::position(env, source, 0.0f, last)
        && world_render::position(env, target, 1.0f, goal);

    if(!known) {
        return false;
    }

    double move_x = now[0] - last[0];
    double move_z = now[2] - last[2];
    double to_x = goal[0] - now[0];
    double to_z = goal[2] - now[2];
    double move_len = std::hypot(move_x, move_z);
    double to_len = std::hypot(to_x, to_z);

    if(move_len == 0.0 || to_len == 0.0) {
        return false;
    }

    double dot = (move_x * to_x + move_z * to_z) / (move_len * to_len);

    return dot >= std::cos(kApproachAngle / kDegrees);
}

double distance(JNIEnv* env, jobject self, jobject target) {
    double from[3];
    double to[3];

    if(!world_render::position(env, self, 1.0f, from) || !world_render::position(env, target, 1.0f, to)) {
        return 0.0;
    }

    double dx = to[0] - from[0];
    double dy = to[1] - from[1];
    double dz = to[2] - from[2];

    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

bool counter_hit(JNIEnv* env, jobject self, jobject target) {
    if(player::hurt_time(env, target) != 0) {
        return true;
    }

    if(been_hurt(env, self) && player::hurt_time(env, self) <= kMaxHurtTime - 1) {
        return true;
    }

    if(distance(env, self, target) < kCloseRange) {
        return true;
    }

    return !moving_towards(env, target, self) || !moving_towards(env, self, target);
}

bool should_skip(JNIEnv* env, jobject self, jobject target) {
    bool bot = player::kind_of(env, target) != player::Kind::Player || anti_bot::is_bot(env, target);

    if(bot || random_between(0.0f, 100.0f) >= chance) {
        return false;
    }

    if(mode == Mode::Counter) {
        return !counter_hit(env, self, target);
    }

    return player::hurt_time(env, self) <= 0 && ms_since(last_hit) < pause_ms;
}

bool decide(JNIEnv* env, jobject self, jobject target) {
    bool skip = should_skip(env, self, target);

    if(!skip) {
        last_hit = Clock::now();
    }

    return skip;
}

bool skip_attack(JNIEnv* env, jobject target) {
    bool decided = pending && ms_since(pending_at) < kPendingMs;
    pending = false;

    if(decided) {
        return pending_skip;
    }

    jobject self = active && target ? Game::instance().local_player(env) : nullptr;
    bool skip = self && decide(env, self, target);
    jni_util::drop(env, {self});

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

jboolean JNICALL native_swing(JNIEnv* env, jclass, jobject self) {
    if(!active) {
        return JNI_FALSE;
    }

    Hit hit = Hit::Miss;
    jobject target = looked_at(env, hit);
    bool skip = target ? decide(env, self, target) : hit == Hit::Miss;
    pending = target != nullptr;
    pending_skip = skip;
    pending_at = Clock::now();
    jni_util::drop(env, {target});

    if(skip && fake_swing && super_swing) {
        env->CallNonvirtualVoidMethod(self, swing_super, super_swing);
        jni_util::clear(env);
    }

    return skip ? JNI_TRUE : JNI_FALSE;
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

void patch_swing(JNIEnv* env, jobject self) {
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !find_swing(env, self)) {
        wraith_log << "[Wraith] Hit Select: swing=0" << std::endl;

        return;
    }

    helper_name = jni_util::class_name(patcher, swinger) + "$HitSelect";
    helper = class_patch::native_helper(env, swinger, helper_name, {
        {"swing", kCheckSig, reinterpret_cast<void*>(native_swing)},
    });
    gate = class_patch::has_gate(env, helper);
    bool swing = helper && class_patch::retransform(env, patcher, swinger);
    wraith_log << "[Wraith] Hit Select: patched " << helper_name << " swing=" << swing << std::endl;
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject self = module.enabled && playing ? Game::instance().local_player(env) : nullptr;

    if(self && state == State::Unknown) {
        state = attack::ready(env, self) ? State::Ready : State::Unavailable;
        attack::set_filter(skip_attack);
        patch_swing(env, self);
    }

    if(self) {
        note_hurt(env, self);
    }

    mode = static_cast<Mode>(module.setting("Mode")->mode_index);
    pause_ms = static_cast<long>(module.setting("Pause")->float_val);
    chance = module.setting("Chance")->float_val;
    fake_swing = module.setting("Fake Swing")->bool_val;
    active = module.enabled && state == State::Ready;
    class_patch::set_gate(env, helper, active);
    attack::use(env, attack::kHitSelect, active);
    jni_util::drop(env, {self});
}
}
}
