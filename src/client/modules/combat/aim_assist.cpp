#include "../module.h"
#include "../../input/input.h"
#include "../../jni/camera_split.h"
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
    Setting target = make_mode("Target", {"Health", "Hurt Time", "Distance", "Aim Angle"});
    target.visible_if = "Mode";
    target.visible_mode = 1;
    module.settings.push_back(make_mode("Aim", {"Regular", "Silent"}));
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
    bool close = false;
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

using Clock = std::chrono::steady_clock;

struct Feel {
    float pull;
    float rate;
};

enum class AimMode {
    Regular,
    Silent
};

enum class Mode {
    Single,
    Switch
};

struct Move {
    int forward;
    int strafe;
};

struct Spring {
    float vel = 0.0f;
};


struct Track {
    bool on = false;
    Clock::time_point since;
    Clock::time_point seen;
    float yaw = 0.0f;
    float pitch = 0.0f;
};

enum class Priority {
    Health,
    HurtTime,
    Distance,
    Angle
};

constexpr double kEyeHeight = 1.62;
constexpr double kSneakDrop = 0.08;
constexpr double kEdge = 0.1;
constexpr float kChest = 0.6f;
constexpr Feel kRegular = {40.0f, 360.0f};
constexpr Feel kLock = {90.0f, 720.0f};
constexpr Feel kReturn = {35.0f, 360.0f};
constexpr float kMaxStep = 0.05f;
constexpr float kDrift = 3.0f;
constexpr double kDegrees = 180.0 / 3.14159265358979323846;
constexpr float kSettle = 0.1f;
constexpr double kClose = 0.3;
constexpr double kCentered = 0.1;
constexpr float kFlip = 150.0f;
constexpr float kFollowMax = 20.0f;
constexpr float kMargin = 0.25f;
constexpr auto kGrace = std::chrono::milliseconds(150);
const char* const kMoveKeys[] = {"key.forward", "key.back", "key.left", "key.right"};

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
float real_yaw = 0.0f;
float real_pitch = 0.0f;
float sent_yaw = 0.0f;
float sent_pitch = 0.0f;
float carry_yaw = 0.0f;
float carry_pitch = 0.0f;
float unit = 0.0f;
Track track;
Spring spin_yaw;
Spring spin_pitch;
bool fixing = false;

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
    aim.yaw_mid = yaw_to(eye, (min[0] + max[0]) / 2.0, (min[2] + max[2]) / 2.0, yaw);
    aim.yaw_lo = aim.yaw_mid;
    aim.yaw_hi = aim.yaw_mid;

    for(int corner = 0; corner < 4; corner++) {
        float off = yaw_to(eye, corner & 1 ? max[0] : min[0], corner & 2 ? max[2] : min[2], yaw);
        off = aim.yaw_mid + wrap_degrees(off - aim.yaw_mid);
        aim.yaw_lo = std::min(aim.yaw_lo, off);
        aim.yaw_hi = std::max(aim.yaw_hi, off);
    }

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

    double gx = eye[0] - std::clamp(eye[0], min[0], max[0]);
    double gz = eye[2] - std::clamp(eye[2], min[2], max[2]);
    aim.close = gx * gx + gz * gz < kClose * kClose;
    yaw_span(eye, min, max, yaw, aim);
    aim.off = aim.close ? 0.0f : aim.off;
    double dx = (min[0] + max[0]) / 2.0 - eye[0];
    double dz = (min[2] + max[2]) / 2.0 - eye[2];
    double flat = std::sqrt(dx * dx + dz * dz);

    if(flat < kCentered) {
        aim.yaw_mid = 0.0f;
        aim.yaw_lo = -180.0f;
        aim.yaw_hi = 180.0f;
    }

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
    float values[] = {aim.hp, static_cast<float>(aim.hurt), aim.dist, std::fabs(aim.yaw_mid)};

    Priority used = mode == Mode::Single ? Priority::Angle : priority;

    return values[static_cast<int>(used)];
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

float committed(const Spring& spring, float diff) {
    bool reversed = std::fabs(diff) > kFlip && spring.vel * diff < 0.0f;

    return reversed ? diff + std::copysign(360.0f, spring.vel) : diff;
}

float glide(Spring& spring, float diff, float speed, float dt, const Feel& feel) {
    diff = committed(spring, diff);
    float omega = speed / 100.0f * feel.pull * strength;
    float cap = speed / 100.0f * feel.rate * strength;
    float x = omega * dt;
    float decay = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
    float temp = (spring.vel - omega * diff) * dt;
    spring.vel = std::clamp((spring.vel - omega * temp) * decay, -cap, cap);
    float step = std::clamp(diff + (temp - diff) * decay, -cap * dt, cap * dt);

    if((step - diff) * diff > 0.0f) {
        spring.vel = 0.0f;
        return diff;
    }

    return step;
}

void calm() {
    spin_yaw.vel = 0.0f;
    spin_pitch.vel = 0.0f;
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

float quantize(float value) {
    return unit > 0.0f ? std::round(value / unit) * unit : value;
}

void place_real(JNIEnv* env, jobject self, const player::Rotations& rot, float yaw, float pitch) {
    float yaw_now = env->GetFloatField(self, rot.fids[player::Yaw]);
    float pitch_now = env->GetFloatField(self, rot.fids[player::Pitch]);
    nudge(env, self, rot.fids[player::Yaw], rot.fids[player::PrevYaw], yaw - yaw_now, 0.0f);
    nudge(env, self, rot.fids[player::Pitch], rot.fids[player::PrevPitch], pitch - pitch_now, 90.0f);
}

void end_silent(JNIEnv* env, jobject self, const player::Rotations& rot, bool sync) {
    if(sync) {
        place_real(env, self, rot, camera_split::yaw(), camera_split::pitch());
    }

    camera_split::hold(env, self, camera_split::kSilent, false);
    track.on = false;
}

bool start_silent(JNIEnv* env, jobject self) {
    bool free = !camera_split::held(camera_split::kFreelook);

    if(!armed || !free || !camera_split::ready(env, self)) {
        return false;
    }

    camera_split::hold(env, self, camera_split::kSilent, true);
    real_yaw = sent_yaw = camera_split::yaw();
    real_pitch = sent_pitch = camera_split::pitch();
    track.on = false;
    calm();

    return true;
}

float inside(float value, float lo, float hi) {
    float pad = std::min(kMargin * (hi - lo), (hi - lo) / 2.0f);

    return std::clamp(value, lo + pad, hi - pad);
}

void follow(const Aim& aim, float cam_yaw, bool vertical) {
    float mid = cam_yaw + aim.yaw_mid;
    float center = pitch_center(aim);

    if(track.on && track.since == switched_at) {
        real_yaw += std::clamp(wrap_degrees(mid - track.yaw), -kFollowMax, kFollowMax);
        real_pitch += vertical ? std::clamp(center - track.pitch, -kFollowMax, kFollowMax) : 0.0f;
    }

    track = {true, switched_at, Clock::now(), mid, center};
}

void approach(float yaw_gap, float pitch_gap, float h, float v, float dt, const Feel& feel) {
    real_yaw += glide(spin_yaw, yaw_gap, h, dt, feel);
    real_pitch = std::clamp(real_pitch + glide(spin_pitch, pitch_gap, v, dt, feel), -90.0f, 90.0f);
}

void lock_on(const Aim& aim, float cam_yaw, float h, float v, float dt) {
    track.on = track.on && !aim.close;

    if(!aim.close) {
        follow(aim, cam_yaw, v > 0.0f);
    }

    float diff = wrap_degrees(real_yaw - cam_yaw);
    float yaw_gap = wrap_degrees(inside(diff, aim.yaw_lo, aim.yaw_hi) - diff);
    float pitch_gap = aim.close ? 0.0f : inside(real_pitch, aim.pitch_top, aim.pitch_bottom) - real_pitch;
    approach(yaw_gap, pitch_gap, h, v, dt, aim.close ? kReturn : kLock);
}

bool settle(float cam_yaw, float cam_pitch, float h, float dt) {
    float yaw_gap = wrap_degrees(cam_yaw - real_yaw);
    float pitch_gap = cam_pitch - real_pitch;
    track.on = false;
    approach(yaw_gap, pitch_gap, h, h, dt, kReturn);

    return std::fabs(yaw_gap) < kSettle && std::fabs(pitch_gap) < kSettle;
}

void send_real(JNIEnv* env, jobject self, const player::Rotations& rot) {
    sent_yaw += quantize(real_yaw - sent_yaw);
    sent_pitch = std::clamp(sent_pitch + quantize(real_pitch - sent_pitch), -90.0f, 90.0f);
    place_real(env, self, rot, sent_yaw, sent_pitch);
}

bool waiting() {
    return track.on && Clock::now() - track.seen < kGrace;
}

void silent(JNIEnv* env, Module& module, jobject self, const player::Rotations& rot, float dt) {
    bool live = camera_split::held(camera_split::kSilent);
    bool lost = camera_split::held(camera_split::kFreelook) || !camera_split::tracking(env, self);

    if(live && lost) {
        end_silent(env, self, rot, false);
        return;
    }

    if(!live && !start_silent(env, self)) {
        return;
    }

    float cam_yaw = camera_split::yaw();
    float cam_pitch = camera_split::pitch();
    float h = module.setting("H Speed")->float_val;
    float v = module.setting("V Speed")->float_val;
    Aim aim;
    bool found = armed && pick_target(env, module, self, 1.0f, cam_yaw, aim);

    if(found) {
        lock_on(aim, cam_yaw, h, v, dt);
        send_real(env, self, rot);
        return;
    }

    if(waiting()) {
        return;
    }

    bool done = settle(cam_yaw, cam_pitch, h, dt);
    send_real(env, self, rot);

    if(done) {
        end_silent(env, self, rot, true);
    }
}

void turn(JNIEnv* env, Module& module, jobject self, const player::Rotations& rot, float partial, float dt) {
    float yaw = env->GetFloatField(self, rot.fids[player::Yaw]);
    float pitch = env->GetFloatField(self, rot.fids[player::Pitch]);
    Aim aim;

    if(!pick_target(env, module, self, partial, yaw, aim)) {
        calm();
        return;
    }

    float pitch_goal = aim.close ? pitch : pitch_center(aim);
    carry_yaw += glide(spin_yaw, aim.yaw_mid, module.setting("H Speed")->float_val, dt, kRegular);
    carry_pitch += glide(spin_pitch, pitch_goal - pitch, module.setting("V Speed")->float_val, dt, kRegular);
    float yaw_step = quantize(carry_yaw);
    float pitch_step = quantize(carry_pitch);
    carry_yaw -= yaw_step;
    carry_pitch -= pitch_step;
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

    if(!was_armed) {
        calm();
    }

    float dt = was_armed ? std::min(std::chrono::duration<float>(now - last_frame).count(), kMaxStep) : 0.0f;
    last_frame = now;

    return dt;
}

void steer(JNIEnv* env, Module& module, jobject self, const player::Rotations& rot, float partial, float dt) {
    AimMode mode = static_cast<AimMode>(module.setting("Aim")->mode_index);

    if(mode == AimMode::Silent) {
        silent(env, module, self, rot, dt);
        return;
    }

    if(camera_split::held(camera_split::kSilent)) {
        end_silent(env, self, rot, true);
    }

    if(armed) {
        turn(env, module, self, rot, partial, dt);
    }
}

void draw(JNIEnv* env, const world_render::View& view) {
    if(!view.through) {
        return;
    }

    bool running = armed || camera_split::held(camera_split::kSilent);
    float dt = running ? frame_time() : 0.0f;
    was_armed = running;

    if(!armed && locked) {
        release_lock(env);
    }

    jobject self = running && dt > 0.0f ? Game::instance().local_player(env) : nullptr;
    const player::Rotations* rot = self ? player::rotations(env, self) : nullptr;

    if(rot) {
        unit = player::mouse_step(env);
        drift(dt);
        steer(env, *owner, self, *rot, view.partial, dt);
    }

    jni_util::drop(env, {self});
}

Move wanted_move(JNIEnv* env) {
    Input& input = Input::instance();
    int forward = (input.held(env, "key.forward") ? 1 : 0) - (input.held(env, "key.back") ? 1 : 0);
    int strafe = (input.held(env, "key.left") ? 1 : 0) - (input.held(env, "key.right") ? 1 : 0);

    return {forward, strafe};
}

void heading(const Move& move, float yaw, double out[2]) {
    double rad = yaw / kDegrees;
    out[0] = move.strafe * std::cos(rad) - move.forward * std::sin(rad);
    out[1] = move.forward * std::cos(rad) + move.strafe * std::sin(rad);
}

Move closest_move(const Move& wanted, float camera_yaw, float real_yaw) {
    double goal[2];
    heading(wanted, camera_yaw, goal);
    Move best = {0, 0};
    double best_dot = -2.0;

    for(int idx = 0; idx < 9; idx++) {
        Move option = {idx / 3 - 1, idx % 3 - 1};
        double dir[2];
        heading(option, real_yaw, dir);
        double len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1]);
        double dot = len > 0.0 ? (dir[0] * goal[0] + dir[1] * goal[1]) / len : -1.0;

        if(dot > best_dot) {
            best = option;
            best_dot = dot;
        }
    }

    return best;
}

void press_move(JNIEnv* env, const Move& move) {
    Input& input = Input::instance();
    bool downs[] = {move.forward > 0, move.forward < 0, move.strafe > 0, move.strafe < 0};

    for(int idx = 0; idx < 4; idx++) {
        jobject key = input.keybind(kMoveKeys[idx]);

        if(key) {
            input.set_keybind_down(env, key, downs[idx]);
        }
    }
}

void release_moves(JNIEnv* env) {
    for(const char* description : kMoveKeys) {
        Input::instance().release_keybind(env, description);
    }
}

void move_fix(JNIEnv* env, bool playing) {
    float turned = wrap_degrees(sent_yaw - camera_split::yaw());
    bool on = playing && camera_split::held(camera_split::kSilent) && std::fabs(turned) > kSettle;
    Move wanted = wanted_move(env);

    if(on && (wanted.forward || wanted.strafe)) {
        press_move(env, closest_move(wanted, camera_split::yaw(), sent_yaw));
        fixing = true;
        return;
    }

    if(fixing) {
        release_moves(env);
    }

    fixing = false;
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
    move_fix(env, playing);
}
}
}
