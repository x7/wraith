#include "../module.h"
#include "../rotation.h"
#include "../../core/log.h"
#include "../../jni/attack.h"
#include "../../jni/class_patch.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/swing.h"
#include "../../jni/tab_list.h"
#include "../../jni/world_render.h"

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
    module.name = "Knockback Displacement";
    module.category = "Combat";
    module.description = "Flicks your yaw on sprint hits so they fly sideways";
    module.settings.push_back(make_mode("Direction", {"Left", "Right"}));
    Setting angle = make_slider("Angle", 45.0f, 5.0f, 180.0f, 5.0f);
    angle.suffix = "°";
    module.settings.push_back(angle);
    Setting cooldown = make_slider("Cooldown", 0.0f, 0.0f, 2000.0f, 50.0f);
    cooldown.suffix = "ms";
    module.settings.push_back(cooldown);
    module.update = update;

    return module;
}

RegisterModule registration(create);

enum class Direction {
    Left,
    Right
};

enum class WalkState {
    Unknown,
    Ready,
    Unavailable
};

using Clock = std::chrono::steady_clock;

constexpr auto kLateHit = std::chrono::milliseconds(150);
constexpr auto kPingRefresh = std::chrono::seconds(1);
constexpr int kTickMs = 50;
constexpr float kLookStep = 360.0f / 256.0f;
const char* kWalkSig = "(Ljava/lang/Object;)V";

bool active = false;
float flick_yaw = 45.0f;
float cooldown_ms = 0.0f;
jobject held_target = nullptr;
bool swing_held = false;
Clock::time_point swung_at;
Clock::time_point ping_checked;
Clock::time_point last_land;
int hittable_hurt = 1;
bool flicked_look_sent = false;

WalkState walk_state = WalkState::Unknown;
jvmtiEnv* patcher = nullptr;
jclass walker = nullptr;
jclass helper = nullptr;
bool gate = false;
std::string helper_name;
std::string walk_name;

int walking_score(const std::vector<class_patch::Instruction>& code) {
    bool packed_yaw = false;
    bool packed_circle = false;
    bool look = false;

    for(const class_patch::Instruction& ins : code) {
        packed_yaw = packed_yaw || ins.number == 256.0;
        packed_circle = packed_circle || ins.number == 360.0;
        look = look || (ins.op == 0xB7 && ins.name == "<init>" && ins.desc.find("FFZ)V") != std::string::npos);
    }

    if(packed_yaw && packed_circle && look) {
        return 3;
    }

    if(packed_yaw && packed_circle) {
        return 2;
    }

    return look ? 1 : 0;
}

bool learn_walk(JNIEnv* env, jclass cls) {
    int best = 0;
    std::string name;

    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        bool shaped = method.sig == "()V" && !(method.mods & jni_util::kNoBody);
        std::vector<class_patch::Instruction> code = shaped ? class_patch::live_code(patcher, cls, method.id)
                                                            : std::vector<class_patch::Instruction>();
        int score = code.empty() ? 0 : walking_score(code);

        if(score > best) {
            best = score;
            name = method.name;
        }
    }

    if(best < 1) {
        return false;
    }

    walker = static_cast<jclass>(env->NewGlobalRef(cls));
    walk_name = name;

    return walker != nullptr;
}

bool find_walk(JNIEnv* env, jobject self) {
    jclass cls = env->GetObjectClass(self);
    bool found = false;
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        found = learn_walk(env, current);

        return found;
    });
    env->DeleteLocalRef(cls);

    return found;
}

std::vector<unsigned char> prefix_walk(const unsigned char* data, size_t length) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, walk_name, "()V", info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t walk_ref = pool.method_ref(pool.class_ref(helper_name), "walk", kWalkSig);
    std::vector<uint8_t> prefix = {
        0x2A,
        0xB8, static_cast<uint8_t>(walk_ref >> 8), static_cast<uint8_t>(walk_ref),
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, gate ? class_patch::gated(pool, helper_name, prefix) : prefix, 1);
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(redefined && helper && env->IsSameObject(redefined, walker)) {
        class_patch::hand_back(jvmti, prefix_walk(data, static_cast<size_t>(length)), new_length, new_data);
    }
}

float packet_yaw(float angle) {
    float yaw = std::round(angle / kLookStep) * kLookStep;

    if(std::fabs(yaw) < kLookStep * 0.5f) {
        yaw = std::copysign(kLookStep, angle);
    }

    return yaw;
}

bool cooling() {
    auto wait = std::chrono::milliseconds(static_cast<int>(cooldown_ms));

    return cooldown_ms > 0.0f && Clock::now() - last_land < wait;
}

bool worth_flick(JNIEnv* env, jobject self, jobject target) {
    bool living = target && player::is_living(env, target);

    return living && !cooling() && player::hurt_time(env, target) <= hittable_hurt && player::sprinting(env, self);
}

swing::Choice check_swing(JNIEnv* env, jobject self) {
    if(!active || held_target || swing_held) {
        return swing::Choice::Send;
    }

    Hit hit = Hit::Miss;
    jobject target = Game::instance().looked_at(env, hit);
    bool worth = worth_flick(env, self, target);
    jni_util::drop(env, {target});

    if(!worth) {
        return swing::Choice::Send;
    }

    swing_held = true;
    swung_at = Clock::now();

    return swing::Choice::Drop;
}

void send_swing(JNIEnv* env) {
    jobject self = Game::instance().local_player(env);

    if(self) {
        swing::send(env, self);
    }

    jni_util::drop(env, {self});
}

void drop_held(JNIEnv* env) {
    if(held_target) {
        rotation::unflick(env);
        jni_util::drop_global(env, {held_target});
        held_target = nullptr;
    }

    flicked_look_sent = false;
}

void land_hit(JNIEnv* env) {
    if(!held_target) {
        return;
    }

    send_swing(env);
    attack::perform(env, held_target);
    drop_held(env);
    last_land = Clock::now();
}

void JNICALL native_walk(JNIEnv* env, jclass, jobject) {
    if(held_target && flicked_look_sent) {
        land_hit(env);
        return;
    }

    if(held_target) {
        flicked_look_sent = true;
        return;
    }

    if(swing_held && Clock::now() - swung_at > kLateHit) {
        swing_held = false;
        send_swing(env);
    }
}

void draw(JNIEnv* env, const world_render::View& view) {
    if(view.through && held_target && walk_state != WalkState::Ready) {
        land_hit(env);
    }
}

bool take_hit(JNIEnv* env, jobject target) {
    if(!swing_held) {
        return false;
    }

    swing_held = false;
    jobject self = Game::instance().local_player(env);
    bool flicked = self && rotation::flick(env, self, packet_yaw(flick_yaw));

    if(flicked) {
        player::stale_reported(env, self);
    }

    jni_util::drop(env, {self});

    if(!flicked) {
        send_swing(env);
        return false;
    }

    held_target = env->NewGlobalRef(target);
    flicked_look_sent = false;

    return true;
}

bool walk_ready(JNIEnv* env, jobject self) {
    if(walk_state != WalkState::Unknown) {
        return walk_state == WalkState::Ready;
    }

    walk_state = WalkState::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !find_walk(env, self)) {
        wraith_log << "[Wraith] Knockback displacement: walking update not found" << std::endl;

        return false;
    }

    helper_name = jni_util::class_name(patcher, walker) + "$Displacement";
    helper = class_patch::native_helper(env, walker, helper_name, {
        {"walk", kWalkSig, reinterpret_cast<void*>(native_walk)},
    });
    gate = class_patch::has_gate(env, helper);
    bool ok = helper && class_patch::retransform(env, patcher, walker);
    walk_state = ok ? WalkState::Ready : WalkState::Unavailable;
    wraith_log << "[Wraith] Knockback displacement: patched " << helper_name << "." << walk_name << " ok=" << ok << std::endl;

    return ok;
}

void refresh_ping(JNIEnv* env, jobject self) {
    if(Clock::now() - ping_checked < kPingRefresh) {
        return;
    }

    ping_checked = Clock::now();
    tab_list::Entries tab;
    auto found = tab_list::entries(env, tab) ? tab.find(player::name(env, self)) : tab.end();
    int ping = found == tab.end() ? 0 : std::max(found->second, 0);
    hittable_hurt = (ping + kTickMs - 1) / kTickMs + 1;
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject self = module.enabled && playing ? Game::instance().local_player(env) : nullptr;

    if(self) {
        walk_ready(env, self);
    }

    active = self && attack::ready(env, self) && attack::replays() && swing::ready(env, self) && world_render::ready(env, draw);

    if(active) {
        refresh_ping(env, self);
    }

    jni_util::drop(env, {self});
    attack::set_takeover(take_hit);
    attack::use(env, attack::kDisplacement, active);
    swing::add_check(check_swing, 1);
    swing::use(env, swing::kDisplacement, active);
    class_patch::set_gate(env, helper, active);
    Direction direction = static_cast<Direction>(module.setting("Direction")->mode_index);
    float angle = module.setting("Angle")->float_val;
    flick_yaw = direction == Direction::Right ? angle : -angle;
    cooldown_ms = module.setting("Cooldown")->float_val;

    if(!active) {
        drop_held(env);
        swing_held = false;
    }
}
}
}
