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
constexpr int kReplyTicks = 2;
constexpr double kMovedCheck = 9.0E-4;
constexpr double kMoveSq = 0.01;
constexpr float kLookStep = 360.0f / 256.0f;
constexpr double kEyeHeight = 1.62;
constexpr double kSneakDrop = 0.08;
constexpr double kEdge = 0.1;
constexpr double kInside = 0.1;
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
int ping_ms = 0;
bool flicked_look_sent = false;
bool facing_target = false;
jobject struck = nullptr;
Clock::time_point struck_at;

WalkState walk_state = WalkState::Unknown;
jvmtiEnv* patcher = nullptr;
jclass walker = nullptr;
jclass helper = nullptr;
bool gate = false;
std::string helper_name;
std::string walk_name;
std::string tick_name;

int walking_score(const std::vector<class_patch::Instruction>& code) {
    bool packed_yaw = false;
    bool packed_circle = false;
    bool moved_check = false;
    bool look = false;

    for(const class_patch::Instruction& ins : code) {
        packed_yaw = packed_yaw || ins.number == 256.0;
        packed_circle = packed_circle || ins.number == 360.0;
        moved_check = moved_check || ins.number == kMovedCheck;
        look = look || (ins.op == 0xB7 && ins.name == "<init>" && ins.desc.find("FFZ)V") != std::string::npos);
    }

    int score = (packed_yaw && packed_circle ? 4 : 0) + (look ? 1 : 0);

    return score && moved_check ? score + 2 : score;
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

bool calls_walk(const std::vector<class_patch::Instruction>& code) {
    for(const class_patch::Instruction& ins : code) {
        bool invoke = ins.op == 0xB6 || ins.op == 0xB7 || ins.op == 0xB9;

        if(invoke && ins.name == walk_name) {
            return true;
        }
    }

    return false;
}

bool learn_tick(jclass cls) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(patcher, cls)) {
        bool shaped = method.sig == "()V" && method.name != walk_name && !(method.mods & jni_util::kNoBody);
        std::vector<class_patch::Instruction> code = shaped ? class_patch::live_code(patcher, cls, method.id)
                                                            : std::vector<class_patch::Instruction>();

        if(calls_walk(code)) {
            tick_name = method.name;

            return true;
        }
    }

    return false;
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

std::vector<unsigned char> prefix_native(const unsigned char* data, size_t length, const std::string& method, const char* native) {
    class_patch::ClassInfo info;
    size_t code_pos = class_patch::find_code(data, method, "()V", info);

    if(!code_pos) {
        return {};
    }

    class_patch::ClassWriter pool(info.pool_count);
    uint16_t native_ref = pool.method_ref(pool.class_ref(helper_name), native, kWalkSig);
    std::vector<uint8_t> prefix = {
        0x2A,
        0xB8, static_cast<uint8_t>(native_ref >> 8), static_cast<uint8_t>(native_ref),
    };

    return class_patch::insert_prefix(data, length, info, code_pos, pool, gate ? class_patch::gated(pool, helper_name, prefix) : prefix, 1);
}

std::vector<unsigned char> prefix_player(const unsigned char* data, size_t length) {
    std::vector<unsigned char> walk = prefix_native(data, length, walk_name, "walk");

    if(walk.empty() || tick_name.empty()) {
        return walk;
    }

    return prefix_native(walk.data(), walk.size(), tick_name, "tick");
}

void JNICALL on_class_file(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject loader, const char* name, jobject domain,
    jint length, const unsigned char* data, jint* new_length, unsigned char** new_data) {
    if(redefined && helper && env->IsSameObject(redefined, walker)) {
        class_patch::hand_back(jvmti, prefix_player(data, static_cast<size_t>(length)), new_length, new_data);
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

bool awaiting_reply(JNIEnv* env, jobject target) {
    auto wait = std::chrono::milliseconds(ping_ms + kReplyTicks * kTickMs);

    return struck && Clock::now() - struck_at < wait && env->IsSameObject(struck, target);
}

void forget_struck(JNIEnv* env) {
    jni_util::drop_global(env, {struck});
    struck = nullptr;
}

void note_hit(JNIEnv* env, jobject target) {
    bool opening = active && player::is_living(env, target) && player::hurt_time(env, target) == 0;

    if(!opening || awaiting_reply(env, target)) {
        return;
    }

    forget_struck(env);
    struck = env->NewGlobalRef(target);
    struck_at = Clock::now();
}

bool moving(JNIEnv* env, jobject self) {
    double motion[2];

    if(!player::horizontal_motion(env, self, motion)) {
        return false;
    }

    return motion[0] * motion[0] + motion[1] * motion[1] > kMoveSq;
}

bool worth_flick(JNIEnv* env, jobject self, jobject target) {
    bool living = target && player::is_living(env, target);
    bool hittable = living && player::hurt_time(env, target) <= hittable_hurt && !awaiting_reply(env, target);

    return hittable && !cooling() && player::sprinting(env, self) && moving(env, self);
}

swing::Choice check_swing(JNIEnv* env, jobject self) {
    if(active && held_target && !flicked_look_sent) {
        return swing::Choice::Drop;
    }

    if(!active || swing_held) {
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
    facing_target = false;
}

void face_held(JNIEnv* env, jobject self) {
    double own[2][3];
    double box[2][3];
    float yaw = rotation::sent_yaw();

    if(!player::bounds(env, self, own[0], own[1]) || !player::bounds(env, held_target, box[0], box[1])) {
        return;
    }

    double drop = player::sneaking(env, self) ? kSneakDrop : 0.0;
    double eye[3] = {(own[0][0] + own[1][0]) / 2.0, own[0][1] + kEyeHeight - drop, (own[0][2] + own[1][2]) / 2.0};
    double top[3] = {(box[0][0] + box[1][0]) / 2.0, box[1][1] - kEdge, (box[0][2] + box[1][2]) / 2.0};
    double bottom[3] = {top[0], box[0][1] + kEdge, top[2]};
    float highest = 0.0f;
    float lowest = 0.0f;

    if(std::hypot(top[0] - eye[0], top[2] - eye[2]) < kInside) {
        return;
    }

    rotation::angles_to(eye, top, yaw, highest);
    rotation::angles_to(eye, bottom, yaw, lowest);
    rotation::face(env, self, yaw, std::clamp(rotation::sent_pitch(), highest, lowest));
}

void turn_back(JNIEnv* env) {
    rotation::unflick(env);
    jobject self = Game::instance().local_player(env);

    if(self) {
        face_held(env, self);
    }

    facing_target = true;
    jni_util::drop(env, {self});
}

void land_hit(JNIEnv* env) {
    if(!held_target) {
        return;
    }

    send_swing(env);

    if(!facing_target) {
        turn_back(env);
    }

    attack::perform(env, held_target);
    drop_held(env);
    last_land = Clock::now();
}

void JNICALL native_tick(JNIEnv* env, jclass, jobject) {
    if(!held_target) {
        return;
    }

    if(flicked_look_sent) {
        land_hit(env);
        return;
    }

    jobject self = Game::instance().local_player(env);
    bool can_flick = self && moving(env, self);
    bool flicked = can_flick && rotation::flick(env, self, packet_yaw(flick_yaw));

    if(flicked) {
        player::stale_reported(env, self);
    }

    jni_util::drop(env, {self});

    if(!flicked) {
        land_hit(env);
    }
}

void JNICALL native_walk(JNIEnv* env, jclass, jobject) {
    if(held_target && !flicked_look_sent) {
        flicked_look_sent = true;
        return;
    }

    if(swing_held && Clock::now() - swung_at > kLateHit) {
        swing_held = false;
        send_swing(env);
    }
}

void draw(JNIEnv* env, const world_render::View& view) {
    if(!view.through || !held_target || !tick_name.empty()) {
        return;
    }

    if(walk_state != WalkState::Ready || Clock::now() - swung_at > kLateHit) {
        land_hit(env);
    }
}

bool take_hit(JNIEnv* env, jobject target) {
    if(active && held_target && flicked_look_sent) {
        if(!facing_target) {
            turn_back(env);
        }

        drop_held(env);
        last_land = Clock::now();

        return false;
    }

    if(active && held_target) {
        return true;
    }

    if(!swing_held) {
        return false;
    }

    swing_held = false;
    held_target = env->NewGlobalRef(target);
    flicked_look_sent = false;
    facing_target = false;

    return true;
}

bool walk_ready(JNIEnv* env, jobject self) {
    if(walk_state != WalkState::Unknown) {
        return walk_state == WalkState::Ready;
    }

    walk_state = WalkState::Unavailable;
    patcher = class_patch::create(env, on_class_file);

    if(!patcher || !find_walk(env, self) || !learn_tick(walker)) {
        wraith_log << "[Wraith] Knockback displacement: walking update not found" << std::endl;

        return false;
    }

    helper_name = jni_util::class_name(patcher, walker) + "$Displacement";
    helper = class_patch::native_helper(env, walker, helper_name, {
        {"walk", kWalkSig, reinterpret_cast<void*>(native_walk)},
        {"tick", kWalkSig, reinterpret_cast<void*>(native_tick)},
    });
    gate = class_patch::has_gate(env, helper);
    bool ok = helper && class_patch::retransform(env, patcher, walker);
    walk_state = ok ? WalkState::Ready : WalkState::Unavailable;
    wraith_log << "[Wraith] Knockback displacement: patched " << helper_name << "." << tick_name << "/" << walk_name
               << " ok=" << ok << std::endl;

    return ok;
}

void refresh_ping(JNIEnv* env, jobject self) {
    if(Clock::now() - ping_checked < kPingRefresh) {
        return;
    }

    ping_checked = Clock::now();
    tab_list::Entries tab;
    auto found = tab_list::entries(env, tab) ? tab.find(player::name(env, self)) : tab.end();
    ping_ms = found == tab.end() ? 0 : std::max(found->second, 0);
    hittable_hurt = ping_ms / kTickMs + 1;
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
    attack::listen(note_hit);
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
        forget_struck(env);
        swing_held = false;
    }
}
}
}
