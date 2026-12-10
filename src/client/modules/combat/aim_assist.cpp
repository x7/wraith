#include "../module.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../../jni/world_render.h"
#include "weapons.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Aim Assist";
    module.category = "Combat";
    module.description = "Pulls your aim toward targets while you're clicking";
    Setting fov = make_slider("FOV", 90.0f, 0.0f, 360.0f, 5.0f);
    fov.suffix = "°";
    Setting range = make_slider("Range", 4.5f, 0.0f, 10.0f, 0.1f);
    range.suffix = "m";
    Setting delay = make_slider("Switch Delay", 300.0f, 50.0f, 2000.0f, 50.0f);
    delay.suffix = "ms";
    delay.visible_if = "Mode";
    delay.visible_mode = 1;
    Setting target = make_mode("Target", {"Health", "Hurt Time", "Distance"});
    target.visible_if = "Mode";
    target.visible_mode = 1;
    module.settings.push_back(make_mode("Mode", {"Single", "Switch"}));
    module.settings.push_back(delay);
    module.settings.push_back(target);
    module.settings.push_back(make_slider("H Speed", 30.0f, 1.0f, 100.0f, 1.0f));
    module.settings.push_back(make_slider("V Speed", 10.0f, 0.0f, 100.0f, 1.0f));
    module.settings.push_back(fov);
    module.settings.push_back(range);
    module.settings.push_back(make_toggle("Invisibles", false));
    module.settings.push_back(make_toggle("Through Walls", false));
    module.settings.push_back(make_toggle("Disable while breaking blocks", true));
    module.settings.push_back(make_toggle("Holding Weapon", true));
    module.settings.push_back(make_toggle("Ignore Teammates", true));
    module.settings.push_back(make_toggle("Animals", false));
    module.settings.push_back(make_toggle("Mobs", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

struct Aim {
    float yaw_lo = 0.0f;
    float yaw_hi = 0.0f;
    float yaw_mid = 0.0f;
    float pitch_top = 0.0f;
    float pitch_bottom = 0.0f;
    float off = 0.0f;
    float dist = 0.0f;
    float hp = 0.0f;
    int hurt = 0;
};

struct Tuning {
    float range;
    float half_fov;
    bool mobs;
    bool animals;
    bool invisibles;
    bool walls;
    bool teammates;
};

struct Candidate {
    jobject entity;
    Aim aim;
};

enum class Mode {
    Single,
    Switch
};

enum class Priority {
    Health,
    HurtTime,
    Distance
};

using Clock = std::chrono::steady_clock;

constexpr double kEyeHeight = 1.62;
constexpr double kSneakDrop = 0.08;
constexpr double kEdge = 0.1;
constexpr float kChest = 0.6f;
constexpr float kPull = 12.0f;
constexpr float kMaxStep = 0.05f;
constexpr float kDrift = 3.0f;
constexpr double kDegrees = 180.0 / 3.14159265358979323846;

Module* owner = nullptr;
bool armed = false;
bool was_armed = false;
bool click_held = false;
bool mining = false;
Clock::time_point last_frame;
Clock::time_point next_roll;
float strength = 1.0f;
float strength_goal = 1.0f;
jobject locked = nullptr;
Clock::time_point switched_at;

float wrap_degrees(float angle) {
    angle = std::fmod(angle + 180.0f, 360.0f);

    return (angle < 0.0f ? angle + 360.0f : angle) - 180.0f;
}

bool eye_of(JNIEnv* env, jobject self, float partial, double eye[3]) {
    double min[3];
    double max[3];

    if(!world_render::shown_bounds(env, self, partial, min, max)) {
        return false;
    }

    eye[0] = (min[0] + max[0]) / 2.0;
    eye[1] = min[1] + kEyeHeight - (player::sneaking(env, self) ? kSneakDrop : 0.0);
    eye[2] = (min[2] + max[2]) / 2.0;

    return true;
}

double box_distance(const double eye[3], const double min[3], const double max[3]) {
    double sum = 0.0;

    for(int k = 0; k < 3; k++) {
        double gap = eye[k] - std::clamp(eye[k], min[k], max[k]);
        sum += gap * gap;
    }

    return std::sqrt(sum);
}

float yaw_to(const double eye[3], double x, double z, float yaw) {
    return wrap_degrees(static_cast<float>(std::atan2(z - eye[2], x - eye[0]) * kDegrees - 90.0) - yaw);
}

void yaw_span(const double eye[3], const double min[3], const double max[3], float yaw, Aim& aim) {
    aim.yaw_lo = 180.0f;
    aim.yaw_hi = -180.0f;

    for(int corner = 0; corner < 4; corner++) {
        float off = yaw_to(eye, corner & 1 ? max[0] : min[0], corner & 2 ? max[2] : min[2], yaw);
        aim.yaw_lo = std::min(aim.yaw_lo, off);
        aim.yaw_hi = std::max(aim.yaw_hi, off);
    }

    aim.yaw_mid = yaw_to(eye, (min[0] + max[0]) / 2.0, (min[2] + max[2]) / 2.0, yaw);
    bool inside = aim.yaw_lo <= 0.0f && aim.yaw_hi >= 0.0f;
    aim.off = inside ? 0.0f : std::min(std::fabs(aim.yaw_lo), std::fabs(aim.yaw_hi));
}

bool aim_at(JNIEnv* env, jobject entity, const Tuning& tuning, float partial, const double eye[3], float yaw, Aim& aim) {
    double min[3];
    double max[3];

    if(!world_render::shown_bounds(env, entity, partial, min, max)) {
        return false;
    }

    aim.dist = static_cast<float>(box_distance(eye, min, max));

    if(aim.dist > tuning.range) {
        return false;
    }

    yaw_span(eye, min, max, yaw, aim);
    double dx = (min[0] + max[0]) / 2.0 - eye[0];
    double dz = (min[2] + max[2]) / 2.0 - eye[2];
    double flat = std::sqrt(dx * dx + dz * dz);
    aim.pitch_top = static_cast<float>(-std::atan2(max[1] - kEdge - eye[1], flat) * kDegrees);
    aim.pitch_bottom = static_cast<float>(-std::atan2(min[1] + kEdge - eye[1], flat) * kDegrees);

    return aim.off <= tuning.half_fov;
}

bool valid_target(JNIEnv* env, const Tuning& tuning, jobject self, jobject entity, Aim& aim) {
    float max_hp = 0.0f;

    if(!entity || env->IsSameObject(entity, self)) {
        return false;
    }

    player::Kind kind = player::kind_of(env, entity);

    if(!player::kind_wanted(kind, tuning.mobs, tuning.animals)) {
        return false;
    }

    if(!player::health(env, entity, aim.hp, max_hp) || aim.hp <= 0.0f) {
        return false;
    }

    if(!tuning.invisibles && player::invisible(env, entity)) {
        return false;
    }

    aim.hurt = player::hurt_time(env, entity);
    bool check_team = kind == player::Kind::Player && !tuning.teammates;

    return !check_team || !player::same_team(env, self, entity);
}

bool visible(JNIEnv* env, const Tuning& tuning, jobject self, jobject entity) {
    return tuning.walls || player::can_see(env, self, entity);
}

float score(const Aim& aim, Mode mode, Priority priority) {
    float values[] = {aim.hp, static_cast<float>(aim.hurt), aim.dist};

    return mode == Mode::Single ? std::fabs(aim.yaw_mid) : values[static_cast<int>(priority)];
}

size_t best_index(const std::vector<Candidate>& candidates, Mode mode, Priority priority) {
    size_t best = 0;

    for(size_t idx = 1; idx < candidates.size(); idx++) {
        if(score(candidates[idx].aim, mode, priority) < score(candidates[best].aim, mode, priority)) {
            best = idx;
        }
    }

    return best;
}

void release_lock(JNIEnv* env) {
    jni_util::drop_global(env, {locked});
    locked = nullptr;
}

size_t choose(JNIEnv* env, Module& module, const std::vector<Candidate>& candidates) {
    Mode mode = static_cast<Mode>(module.setting("Mode")->mode_index);
    Priority priority = static_cast<Priority>(module.setting("Target")->mode_index);
    long since = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - switched_at).count();
    bool due = mode == Mode::Switch && since >= static_cast<long>(module.setting("Switch Delay")->float_val);

    for(size_t idx = 0; idx < candidates.size() && !due; idx++) {
        if(locked && env->IsSameObject(candidates[idx].entity, locked)) {
            return idx;
        }
    }

    size_t best = best_index(candidates, mode, priority);
    release_lock(env);
    locked = env->NewGlobalRef(candidates[best].entity);
    switched_at = Clock::now();

    return best;
}

Tuning read_tuning(Module& module) {
    Tuning tuning;
    tuning.range = module.setting("Range")->float_val;
    tuning.half_fov = module.setting("FOV")->float_val / 2.0f;
    tuning.mobs = module.setting("Mobs")->bool_val;
    tuning.animals = module.setting("Animals")->bool_val;
    tuning.invisibles = module.setting("Invisibles")->bool_val;
    tuning.walls = module.setting("Through Walls")->bool_val;
    tuning.teammates = !module.setting("Ignore Teammates")->bool_val;

    return tuning;
}

bool pick_target(JNIEnv* env, Module& module, jobject self, float partial, float yaw, Aim& best) {
    double eye[3];
    jobject world = eye_of(env, self, partial, eye) ? player::world(env) : nullptr;
    jobjectArray list = world ? player::entities(env, world) : nullptr;
    jsize len = list ? env->GetArrayLength(list) : 0;
    Tuning tuning = read_tuning(module);
    std::vector<Candidate> candidates;

    for(jsize idx = 0; idx < len; idx++) {
        jobject entity = env->GetObjectArrayElement(list, idx);
        Aim aim;
        bool aimed = valid_target(env, tuning, self, entity, aim) && aim_at(env, entity, tuning, partial, eye, yaw, aim);

        if(aimed && visible(env, tuning, self, entity)) {
            candidates.push_back({entity, aim});
            continue;
        }

        jni_util::drop(env, {entity});
    }

    if(!candidates.empty()) {
        best = candidates[choose(env, module, candidates)].aim;
    }

    for(const Candidate& candidate : candidates) {
        jni_util::drop(env, {candidate.entity});
    }

    jni_util::drop(env, {list, world});

    return !candidates.empty();
}

void drift(float dt) {
    Clock::time_point now = Clock::now();

    if(now >= next_roll) {
        strength_goal = random_between(0.8f, 1.2f);
        next_roll = now + std::chrono::milliseconds(static_cast<int>(random_between(300.0f, 700.0f)));
    }

    strength += (strength_goal - strength) * (1.0f - std::exp(-kDrift * dt));
}

float ease(float diff, float speed, float dt) {
    return diff * (1.0f - std::exp(-speed / 100.0f * kPull * strength * dt));
}

void nudge(JNIEnv* env, jobject self, jfieldID now, jfieldID prev, float step, float limit) {
    float value = env->GetFloatField(self, now);
    float moved = limit > 0.0f ? std::clamp(value + step, -limit, limit) : value + step;
    env->SetFloatField(self, now, moved);
    env->SetFloatField(self, prev, env->GetFloatField(self, prev) + moved - value);
}

float pitch_center(const Aim& aim) {
    return aim.pitch_bottom + (aim.pitch_top - aim.pitch_bottom) * kChest;
}

void turn(JNIEnv* env, Module& module, jobject self, const player::Rotations& rot, float partial, float dt) {
    float yaw = env->GetFloatField(self, rot.fids[player::Yaw]);
    float pitch = env->GetFloatField(self, rot.fids[player::Pitch]);
    Aim aim;

    if(!pick_target(env, module, self, partial, yaw, aim)) {
        return;
    }

    float yaw_step = ease(aim.yaw_mid, module.setting("H Speed")->float_val, dt);
    float pitch_step = ease(pitch_center(aim) - pitch, module.setting("V Speed")->float_val, dt);
    nudge(env, self, rot.fids[player::Yaw], rot.fids[player::PrevYaw], yaw_step, 0.0f);
    nudge(env, self, rot.fids[player::Pitch], rot.fids[player::PrevPitch], pitch_step, 90.0f);
}

bool on_block(JNIEnv* env) {
    Game& game = Game::instance();
    jobject over = game.mouse_over(env);
    bool block = over && game.hit_of(env, over) == Hit::Block;
    jni_util::drop(env, {over});

    return block;
}

bool clicking(JNIEnv* env) {
    Input& input = Input::instance();
    jobject attack = input.keybind("key.attack");

    return attack && input.keybind_held(env, attack);
}

float frame_time() {
    Clock::time_point now = Clock::now();
    float dt = was_armed ? std::min(std::chrono::duration<float>(now - last_frame).count(), kMaxStep) : 0.0f;
    last_frame = now;

    return dt;
}

void draw(JNIEnv* env, const world_render::View& view) {
    if(!view.through) {
        return;
    }

    float dt = armed ? frame_time() : 0.0f;
    was_armed = armed;

    if(!armed && locked) {
        release_lock(env);
    }

    jobject self = armed && dt > 0.0f ? Game::instance().local_player(env) : nullptr;
    const player::Rotations* rot = self ? player::rotations(env, self) : nullptr;

    if(rot) {
        drift(dt);
        turn(env, *owner, self, *rot, view.partial, dt);
    }

    jni_util::drop(env, {self});
}

void track_click(JNIEnv* env, Module& module, bool held) {
    if(held && !click_held) {
        mining = module.setting("Disable while breaking blocks")->bool_val && on_block(env);
    }

    click_held = held;
}

void update(JNIEnv* env, Module& module, bool playing) {
    owner = &module;
    bool held = module.enabled && playing && clicking(env);
    track_click(env, module, held);
    jobject self = held ? Game::instance().local_player(env) : nullptr;
    bool weapon = self && (!module.setting("Holding Weapon")->bool_val || weapons::holding(env, self));
    armed = weapon && !mining && world_render::ready(env, draw);
    jni_util::drop(env, {self});
}
}
}
