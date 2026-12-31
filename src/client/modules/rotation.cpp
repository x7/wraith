#include "rotation.h"
#include "../core/log.h"
#include "../input/input.h"
#include "../jni/camera_split.h"
#include "../jni/class_patch.h"
#include "../jni/game.h"
#include "../jni/jni_util.h"
#include "../jni/world_render.h"
#include "model_yaw.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>

namespace wraith::rotation {
namespace {
using Clock = std::chrono::steady_clock;

struct Move {
    int forward;
    int strafe;
};

struct Request {
    bool fresh = false;
    bool held = false;
    float yaw = 0.0f;
    float pitch = 0.0f;
    float h = 0.0f;
    float v = 0.0f;
    Feel feel = kLock;
    bool keep = false;
};

constexpr float kFlip = 150.0f;
constexpr float kSettle = 0.1f;
constexpr float kBackDone = 0.5f;
constexpr float kMaxStep = 0.05f;
constexpr double kDegrees = 180.0 / 3.14159265358979323846;
constexpr float kArmRate = 20.0f;
constexpr double kAirStep = 0.02;
constexpr size_t kLookSpan = 9;
constexpr double kBrakeSpeed = 0.15;
const char* const kMoveKeys[] = {"key.forward", "key.back", "key.left", "key.right"};

float unit = 0.0f;
float real_y = 0.0f;
float real_p = 0.0f;
float sent_y = 0.0f;
float sent_p = 0.0f;
float back_speed = 100.0f;
Spring spin_yaw;
Spring spin_pitch;
Request request;
Clock::time_point last_frame;
bool fresh_start = false;
bool fixing = false;
float flicked = 0.0f;
bool facing = false;
bool claimed = false;
double drifting[2] = {};
bool braking = false;
double brake_dir[2] = {};

struct Pose {
    float body = 0.0f;
    float head = 0.0f;
    float arm[2] = {};
};

Pose before_flick;

struct Swap {
    bool on = false;
    float rot[player::RotationCount] = {};
    float arm[4] = {};
};

Swap swap;
bool arms_learned = false;
jfieldID arm_fids[4] = {};
jfieldID head_fid = nullptr;
std::string head_field = "none";
float arm_yaw = 0.0f;
float arm_pitch = 0.0f;
Clock::time_point arm_time;

int rotation_read(const class_patch::Instruction& ins, const player::Rotations& rot) {
    bool read = ins.op == 0xB4 && ins.desc == "F";

    for(int i = 0; i < player::RotationCount && read; i++) {
        if(ins.name == rot.names[i]) {
            return i;
        }
    }

    return -1;
}

bool eases_half(const std::vector<class_patch::Instruction>& code, size_t idx) {
    bool stored = code[idx].op == 0xB5 && code[idx].desc == "F";

    return stored && idx >= 12 && code[idx - 1].op == 0x90 && code[idx - 2].op == 0x63 && code[idx - 3].op == 0x6B && code[idx - 4].op == 0x14
        && code[idx - 4].number == 0.5;
}

int arm_axis(const std::vector<class_patch::Instruction>& code, size_t idx, const player::Rotations& rot) {
    for(size_t back = idx - 12; eases_half(code, idx) && back < idx - 4; back++) {
        int read = rotation_read(code[back], rot);

        if(read == player::Yaw || read == player::Pitch) {
            return read == player::Yaw ? 0 : 1;
        }
    }

    return -1;
}

int arm_index(const std::string& name, const std::string names[2]) {
    for(int axis = 0; axis < 2; axis++) {
        if(name == names[axis]) {
            return axis;
        }
    }

    return -1;
}

void learn_prev(JNIEnv* env, jclass cls, const std::vector<class_patch::Instruction>& code, const std::string names[2]) {
    for(size_t idx = 0; idx + 1 < code.size(); idx++) {
        bool copy = code[idx].op == 0xB4 && code[idx + 1].op == 0xB5 && code[idx + 1].desc == "F";
        int axis = copy ? arm_index(code[idx].name, names) : -1;

        if(axis >= 0) {
            arm_fids[axis + 2] = jni_util::field_id(env, cls, code[idx + 1].name.c_str(), "F");
        }
    }
}

void arm_names(const std::vector<class_patch::Instruction>& code, const player::Rotations& rot, std::string names[2]) {
    for(size_t idx = 0; idx < code.size(); idx++) {
        int axis = arm_axis(code, idx, rot);

        if(axis >= 0) {
            names[axis] = code[idx].name;
        }
    }
}

bool learn_arms_in(JNIEnv* env, jclass cls, const player::Rotations& rot) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), cls)) {
        std::vector<class_patch::Instruction> code = class_patch::live_code(jni_util::jvmti(env), cls, method.id);
        std::string names[2];
        arm_names(code, rot, names);

        if(names[0].empty() || names[1].empty()) {
            continue;
        }

        arm_fids[0] = jni_util::field_id(env, cls, names[0].c_str(), "F");
        arm_fids[1] = jni_util::field_id(env, cls, names[1].c_str(), "F");
        learn_prev(env, cls, code, names);

        return true;
    }

    return false;
}

size_t look_start(const std::vector<class_patch::Instruction>& code) {
    size_t idx = 0;

    while(idx + 2 < code.size() && !(code[idx].op == 0x23 && code[idx + 1].op == 0x0C && code[idx + 2].op == 0x95)) {
        idx++;
    }

    return idx + 3;
}

std::string head_name(const std::vector<class_patch::Instruction>& code, const player::Rotations& rot) {
    size_t start = look_start(code);

    for(size_t idx = start; idx < std::min(start + kLookSpan, code.size()); idx++) {
        const std::string& name = code[idx].name;
        bool read = code[idx].op == 0xB4 && code[idx].desc == "F";

        if(read && name != rot.names[player::Pitch] && name != rot.names[player::Yaw]) {
            return name;
        }
    }

    return "";
}

bool learn_head_in(JNIEnv* env, jclass cls, const player::Rotations& rot) {
    for(const jni_util::MethodInfo& method : jni_util::methods_of(jni_util::jvmti(env), cls)) {
        if(method.sig.rfind("(F)L", 0) != 0) {
            continue;
        }

        std::vector<class_patch::Instruction> code = class_patch::live_code(jni_util::jvmti(env), cls, method.id);
        std::string name = head_name(code, rot);

        if(!name.empty()) {
            head_fid = jni_util::field_id(env, cls, name.c_str(), "F");
            head_field = head_fid ? name : "";
            return head_fid != nullptr;
        }
    }

    return false;
}

bool arms_ready() {
    return arm_fids[0] && arm_fids[1] && arm_fids[2] && arm_fids[3];
}

void learn_arms(JNIEnv* env, jobject self, const player::Rotations& rot) {
    arms_learned = true;
    jclass cls = env->GetObjectClass(self);
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        return learn_arms_in(env, current, rot);
    });
    jni_util::walk_hierarchy(env, cls, [&](jclass current) {
        return learn_head_in(env, current, rot);
    });
    jni_util::clear(env);
    env->DeleteLocalRef(cls);
    wraith_log << "[Wraith] Silent view: arms=" << arms_ready() << " head=" << head_field << std::endl;
}

float committed(const Spring& spring, float diff) {
    bool reversed = std::fabs(diff) > kFlip && spring.vel * diff < 0.0f;

    return reversed ? diff + std::copysign(360.0f, spring.vel) : diff;
}

void nudge_value(float& now, float& prev, float step, float limit) {
    float moved = limit > 0.0f ? std::clamp(now + step, -limit, limit) : now + step;
    prev += moved - now;
    now = moved;
}

void nudge(JNIEnv* env, jobject self, jfieldID now_fid, jfieldID prev_fid, float step, float limit) {
    float now = env->GetFloatField(self, now_fid);
    float prev = env->GetFloatField(self, prev_fid);
    nudge_value(now, prev, step, limit);
    env->SetFloatField(self, now_fid, now);
    env->SetFloatField(self, prev_fid, prev);
}

float current(JNIEnv* env, jobject self, const player::Rotations& rot, player::Rotation which) {
    return swap.on ? swap.rot[which] : env->GetFloatField(self, rot.fids[which]);
}

void place_real(JNIEnv* env, jobject self, const player::Rotations& rot, float yaw, float pitch) {
    float yaw_now = current(env, self, rot, player::Yaw);
    float pitch_now = current(env, self, rot, player::Pitch);
    turn_by(env, self, rot, yaw - yaw_now, pitch - pitch_now);
}

void write_view(JNIEnv* env, jobject self, const player::Rotations& rot, const float values[player::RotationCount], const float arms[4]) {
    for(int i = 0; i < player::RotationCount; i++) {
        env->SetFloatField(self, rot.fids[i], values[i]);
    }

    for(int i = 0; i < 4 && arms_ready(); i++) {
        env->SetFloatField(self, arm_fids[i], arms[i]);
    }
}

void follow_arm(float cam_yaw, float cam_pitch) {
    Clock::time_point now = Clock::now();
    float dt = std::min(std::chrono::duration<float>(now - arm_time).count(), kMaxStep);
    float keep = std::pow(0.5f, dt * kArmRate);
    arm_yaw = cam_yaw + (arm_yaw - cam_yaw) * keep;
    arm_pitch = cam_pitch + (arm_pitch - cam_pitch) * keep;
    arm_time = now;
}

void swap_in(JNIEnv* env) {
    jobject self = !swap.on && active() && player::view_mode(env) == 0 ? Game::instance().local_player(env) : nullptr;
    const player::Rotations* rot = self && camera_split::tracking(env, self) ? player::rotations(env, self) : nullptr;

    if(!rot) {
        jni_util::drop(env, {self});
        return;
    }

    for(int i = 0; i < player::RotationCount; i++) {
        swap.rot[i] = env->GetFloatField(self, rot->fids[i]);
    }

    for(int i = 0; i < 4 && arms_ready(); i++) {
        swap.arm[i] = env->GetFloatField(self, arm_fids[i]);
    }

    float cam_yaw = camera_split::yaw();
    float cam_pitch = camera_split::pitch();
    follow_arm(cam_yaw, cam_pitch);
    float view[player::RotationCount] = {};
    view[player::Yaw] = view[player::PrevYaw] = cam_yaw;
    view[player::Pitch] = view[player::PrevPitch] = cam_pitch;
    float arms[4] = {arm_yaw, arm_pitch, arm_yaw, arm_pitch};
    write_view(env, self, *rot, view, arms);
    swap.on = true;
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

Move best_move(const double goal[2], float real) {
    Move best = {0, 0};
    double best_dot = -2.0;

    for(int idx = 0; idx < 9; idx++) {
        Move option = {idx / 3 - 1, idx % 3 - 1};
        double dir[2];
        heading(option, real, dir);
        double len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1]);
        double dot = len > 0.0 ? (dir[0] * goal[0] + dir[1] * goal[1]) / len : -1.0;

        if(dot > best_dot) {
            best = option;
            best_dot = dot;
        }
    }

    return best;
}

void correct(const Move& wanted, double goal[2]) {
    if(wanted.strafe != 0) {
        return;
    }

    double aside = drifting[0] * goal[1] - drifting[1] * goal[0];
    double back = std::clamp(aside / kAirStep, -1.0, 1.0);
    double ahead[2] = {goal[0], goal[1]};
    goal[0] -= ahead[1] * back;
    goal[1] += ahead[0] * back;
}

Move closest_move(const Move& wanted, float cam, float real) {
    double goal[2];
    heading(wanted, cam, goal);
    correct(wanted, goal);

    return best_move(goal, real);
}

Move brake_move() {
    bool still = brake_dir[0] == 0.0 && brake_dir[1] == 0.0;

    return still ? Move{0, 0} : best_move(brake_dir, sent_y);
}

void press_move(JNIEnv* env, const Move& move) {
    Input& input = Input::instance();
    bool forward = move.forward > 0 && !input.is_held_up("key.forward");
    bool downs[] = {forward, move.forward < 0, move.strafe > 0, move.strafe < 0};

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

void move_fix(JNIEnv* env) {
    jobject screen = Game::instance().current_screen(env);
    bool on = !screen && active() && request.keep && std::fabs(wrap(sent_y - camera_split::yaw())) > kSettle;
    Move wanted = wanted_move(env);
    jni_util::drop(env, {screen});

    if(on && (braking || wanted.forward || wanted.strafe)) {
        press_move(env, braking ? brake_move() : closest_move(wanted, camera_split::yaw(), sent_y));
        fixing = true;
        return;
    }

    if(fixing) {
        release_moves(env);
    }

    fixing = false;
}

void calm() {
    spin_yaw.vel = 0.0f;
    spin_pitch.vel = 0.0f;
}

bool start(JNIEnv* env, jobject self) {
    if(camera_split::held(camera_split::kFreelook) || !camera_split::ready(env, self)) {
        return false;
    }

    const player::Rotations* rot = player::rotations(env, self);

    if(rot && !arms_learned) {
        learn_arms(env, self, *rot);
    }

    camera_split::hold(env, self, camera_split::kSilent, true);
    real_y = sent_y = camera_split::yaw();
    real_p = sent_p = camera_split::pitch();
    arm_yaw = arms_ready() ? env->GetFloatField(self, arm_fids[0]) : real_y;
    arm_pitch = arms_ready() ? env->GetFloatField(self, arm_fids[1]) : real_p;
    arm_time = Clock::now();
    fresh_start = true;
    calm();

    return true;
}

void finish(JNIEnv* env, jobject self, const player::Rotations& rot, bool sync) {
    if(sync) {
        float cam = camera_split::yaw();
        float turns = std::round((sent_y - cam) / 360.0f);
        place_real(env, self, rot, cam + turns * 360.0f, camera_split::pitch());
    }

    camera_split::hold(env, self, camera_split::kSilent, false);
}

void approach(float yaw_gap, float pitch_gap, float h, float v, float dt, const Feel& feel) {
    real_y += glide(spin_yaw, yaw_gap, h, dt, feel);
    real_p = std::clamp(real_p + glide(spin_pitch, pitch_gap, v, dt, feel), -90.0f, 90.0f);
}

bool settle(float dt) {
    float yaw_gap = wrap(camera_split::yaw() - real_y);
    float pitch_gap = camera_split::pitch() - real_p;
    approach(yaw_gap, pitch_gap, back_speed, back_speed, dt, kReturn);

    return std::fabs(yaw_gap) < kBackDone && std::fabs(pitch_gap) < kBackDone;
}

void send(JNIEnv* env, jobject self, const player::Rotations& rot) {
    sent_y += quantize(real_y - sent_y);
    sent_p = std::clamp(sent_p + quantize(real_p - sent_p), -90.0f, 90.0f);
    place_real(env, self, rot, sent_y, sent_p);
}

float frame_time() {
    Clock::time_point now = Clock::now();
    float dt = fresh_start ? 0.0f : std::min(std::chrono::duration<float>(now - last_frame).count(), kMaxStep);
    last_frame = now;
    fresh_start = false;

    return dt;
}

bool step(JNIEnv* env, jobject self, const player::Rotations& rot, float dt) {
    if(flicked != 0.0f || facing) {
        send(env, self, rot);
        return false;
    }

    if(request.fresh) {
        approach(wrap(request.yaw - real_y), request.pitch - real_p, request.h, request.v, dt, request.feel);
        send(env, self, rot);
        return false;
    }

    if(request.held) {
        return false;
    }

    bool done = settle(dt);
    send(env, self, rot);

    return done;
}

void frame(JNIEnv* env, const world_render::View& view) {
    if(!view.through || !active()) {
        return;
    }

    float dt = frame_time();
    jobject self = Game::instance().local_player(env);
    const player::Rotations* rot = self ? player::rotations(env, self) : nullptr;
    bool lost = !rot || camera_split::held(camera_split::kFreelook) || !camera_split::tracking(env, self);

    if(lost) {
        camera_split::hold(env, self, camera_split::kSilent, false);
    }

    refresh_step(env);
    bool done = !lost && step(env, self, *rot, dt);

    if(done) {
        finish(env, self, *rot, true);
    }

    claimed = claimed && request.fresh;
    request.fresh = false;
    request.held = false;
    jni_util::drop(env, {self});
    move_fix(env);
    std::fill(drifting, drifting + 2, 0.0);
    braking = false;
}

float* arm_slot(int axis) {
    return swap.on ? &swap.arm[axis] : nullptr;
}

void keep_pose(JNIEnv* env, jobject self) {
    jfieldID body = model_yaw::body_field(env, self);
    before_flick.body = body ? env->GetFloatField(self, body) : 0.0f;
    before_flick.head = head_fid ? env->GetFloatField(self, head_fid) : 0.0f;

    for(int axis = 0; axis < 2 && arms_ready(); axis++) {
        float* slot = arm_slot(axis);
        before_flick.arm[axis] = slot ? *slot : env->GetFloatField(self, arm_fids[axis]);
    }
}

void put_pose(JNIEnv* env, jobject self) {
    jfieldID body = model_yaw::body_field(env, self);

    if(body) {
        env->SetFloatField(self, body, before_flick.body);
    }

    if(head_fid) {
        env->SetFloatField(self, head_fid, before_flick.head);
    }

    for(int axis = 0; axis < 2 && arms_ready(); axis++) {
        float* slot = arm_slot(axis);

        if(slot) {
            *slot = before_flick.arm[axis];
            continue;
        }

        env->SetFloatField(self, arm_fids[axis], before_flick.arm[axis]);
    }
}
}

float wrap(float angle) {
    angle = std::fmod(angle + 180.0f, 360.0f);

    return (angle < 0.0f ? angle + 360.0f : angle) - 180.0f;
}

float glide(Spring& spring, float diff, float speed, float dt, const Feel& feel) {
    diff = committed(spring, diff);
    float omega = speed / 100.0f * feel.pull;
    float cap = speed / 100.0f * feel.rate;
    float x = omega * dt;
    float decay = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
    float temp = (spring.vel - omega * diff) * dt;
    spring.vel = std::clamp((spring.vel - omega * temp) * decay, -cap, cap);
    float moved = std::clamp(diff + (temp - diff) * decay, -cap * dt, cap * dt);

    if((moved - diff) * diff > 0.0f) {
        spring.vel = 0.0f;
        return diff;
    }

    return moved;
}

float quantize(float value) {
    return unit > 0.0f ? std::round(value / unit) * unit : value;
}

void refresh_step(JNIEnv* env) {
    unit = player::mouse_step(env);
}

void turn_by(JNIEnv* env, jobject self, const player::Rotations& rot, float yaw, float pitch) {
    if(swap.on) {
        nudge_value(swap.rot[player::Yaw], swap.rot[player::PrevYaw], yaw, 0.0f);
        nudge_value(swap.rot[player::Pitch], swap.rot[player::PrevPitch], pitch, 90.0f);
        return;
    }

    nudge(env, self, rot.fids[player::Yaw], rot.fids[player::PrevYaw], yaw, 0.0f);
    nudge(env, self, rot.fids[player::Pitch], rot.fids[player::PrevPitch], pitch, 90.0f);
}

void angles_to(const double eye[3], const double point[3], float& yaw, float& pitch) {
    double dx = point[0] - eye[0];
    double dy = point[1] - eye[1];
    double dz = point[2] - eye[2];
    double flat = std::sqrt(dx * dx + dz * dz);
    yaw = static_cast<float>(std::atan2(dz, dx) * kDegrees - 90.0);
    pitch = static_cast<float>(-std::atan2(dy, flat) * kDegrees);
}

bool wish(JNIEnv* env, float yaw, double out[2]) {
    Move wanted = wanted_move(env);
    heading(wanted, yaw, out);

    return wanted.forward != 0 || wanted.strafe != 0;
}

void walk(JNIEnv* env, const double dir[2], float yaw) {
    press_move(env, best_move(dir, yaw));
}

void stop_walk(JNIEnv* env) {
    release_moves(env);
}

bool aim(JNIEnv* env, jobject self, float yaw, float pitch, float h, float v, const Feel& feel, bool keep_move, bool urgent) {
    if(claimed && !urgent) {
        return false;
    }

    if(!world_render::ready(env, frame) || !world_render::frame_start(env, swap_in)) {
        return false;
    }

    if(!active() && !start(env, self)) {
        return false;
    }

    request = {true, false, yaw, std::clamp(pitch, -90.0f, 90.0f), h, v, feel, keep_move};
    back_speed = std::max(h, 1.0f);
    claimed = urgent;

    return true;
}

bool flick(JNIEnv* env, jobject self, float yaw) {
    const player::Rotations* rot = player::rotations(env, self);
    bool hooked = rot && world_render::ready(env, frame) && world_render::frame_start(env, swap_in);

    if(!hooked || (!active() && !start(env, self))) {
        return false;
    }

    keep_pose(env, self);
    flicked = yaw;
    real_y = sent_y + yaw;
    send(env, self, *rot);

    return true;
}

void unflick(JNIEnv* env) {
    jobject self = flicked != 0.0f ? Game::instance().local_player(env) : nullptr;
    const player::Rotations* rot = self ? player::rotations(env, self) : nullptr;

    if(rot) {
        real_y -= flicked;
        send(env, self, *rot);
        put_pose(env, self);
    }

    flicked = 0.0f;
    facing = false;
    jni_util::drop(env, {self});
}

void face(JNIEnv* env, jobject self, float yaw, float pitch) {
    const player::Rotations* rot = player::rotations(env, self);

    if(!rot || (!active() && !start(env, self))) {
        return;
    }

    calm();
    facing = true;
    real_y = sent_y + wrap(yaw - sent_y);
    real_p = pitch;
    send(env, self, *rot);
}

void hold() {
    request.held = active();
}

void straighten(const double delta[3]) {
    drifting[0] = delta[0];
    drifting[1] = delta[2];
}

void brake(const double delta[3]) {
    double speed = std::hypot(delta[0], delta[2]);
    bool slow = speed < kBrakeSpeed;
    brake_dir[0] = slow ? 0.0 : -delta[0] / speed;
    brake_dir[1] = slow ? 0.0 : -delta[2] / speed;
    braking = true;
}

void shift(float yaw, float pitch) {
    if(claimed) {
        return;
    }

    real_y += yaw;
    real_p = std::clamp(real_p + pitch, -90.0f, 90.0f);
}

bool active() {
    return camera_split::held(camera_split::kSilent);
}

float camera_yaw() {
    return camera_split::yaw();
}

float camera_pitch() {
    return camera_split::pitch();
}

float real_yaw() {
    return real_y;
}

float real_pitch() {
    return real_p;
}

float sent_yaw() {
    return sent_y;
}

float sent_pitch() {
    return sent_p;
}

float gap() {
    return std::fabs(wrap(request.yaw - sent_y)) + std::fabs(request.pitch - sent_p);
}

void end_frame(JNIEnv* env) {
    bool posing = flicked != 0.0f || facing;
    bool turned = swap.on || (active() && head_fid && !posing);
    jobject self = turned ? Game::instance().local_player(env) : nullptr;
    const player::Rotations* rot = self ? player::rotations(env, self) : nullptr;

    if(rot && swap.on) {
        write_view(env, self, *rot, swap.rot, swap.arm);
    }

    if(rot && head_fid) {
        env->SetFloatField(self, head_fid, current(env, self, *rot, player::Yaw));
    }

    swap.on = false;
    jni_util::drop(env, {self});
}
}
