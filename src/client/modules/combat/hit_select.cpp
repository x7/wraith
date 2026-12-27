#include "../module.h"
#include "../../jni/attack.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/swing.h"
#include "../../jni/world_render.h"
#include "../utility/anti_bot.h"

#include <chrono>
#include <cmath>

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

State state = State::Unknown;
bool active = false;
Mode mode = Mode::Counter;
long pause_ms = 600;
float chance = 100.0f;
Clock::time_point last_hit;
jweak hurt_body = nullptr;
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

swing::Choice check_swing(JNIEnv* env, jobject self) {
    if(!active) {
        return swing::Choice::Send;
    }

    Hit hit = Hit::Miss;
    jobject target = Game::instance().looked_at(env, hit);
    bool skip = target ? decide(env, self, target) : hit == Hit::Miss;
    pending = target != nullptr;
    pending_skip = skip;
    pending_at = Clock::now();
    jni_util::drop(env, {target});

    if(!skip) {
        return swing::Choice::Send;
    }

    return fake_swing ? swing::Choice::Fake : swing::Choice::Drop;
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject self = module.enabled && playing ? Game::instance().local_player(env) : nullptr;

    if(self && state == State::Unknown) {
        state = attack::ready(env, self) ? State::Ready : State::Unavailable;
        attack::set_filter(skip_attack);
        swing::ready(env, self);
        swing::add_check(check_swing, 0);
    }

    if(self) {
        note_hurt(env, self);
    }

    mode = static_cast<Mode>(module.setting("Mode")->mode_index);
    pause_ms = static_cast<long>(module.setting("Pause")->float_val);
    chance = module.setting("Chance")->float_val;
    fake_swing = module.setting("Fake Swing")->bool_val;
    active = module.enabled && state == State::Ready;
    swing::use(env, swing::kHitSelect, active);
    attack::use(env, attack::kHitSelect, active);
    jni_util::drop(env, {self});
}
}
}
