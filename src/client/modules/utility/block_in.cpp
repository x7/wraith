#include "../module.h"
#include "../rotation.h"
#include "../../core/log.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../movement/edge.h"
#include "items.h"
#include "pacer.h"

#include <array>
#include <chrono>
#include <cmath>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Block In";
    module.category = "Utility";
    module.description = "Surrounds you with blocks";
    Setting speed = make_slider("Rotation Speed", 70.0f, 0.0f, 100.0f, 1.0f);
    speed.suffix = "%";
    Setting delay = make_range("Place Delay", 50.0f, 100.0f, 0.0f, 500.0f, 10.0f);
    delay.suffix = "ms";
    module.settings.push_back(speed);
    module.settings.push_back(delay);
    module.update = update;

    return module;
}

RegisterModule registration(create);

using Cell = std::array<int, 3>;
using Clock = std::chrono::steady_clock;

struct Face {
    Cell target;
    Cell support;
    int axis;
    int side;
};

struct Shape {
    int lo[3];
    int hi[3];
};

struct Dir {
    int axis;
    int side;
};

struct Scene {
    JNIEnv* env;
    jobject self;
    jobject world;
    const double (*box)[3];
    const double* eye;
    float from[2];
};

struct Pick {
    Face face;
    float cost = 1e9f;
    bool ok = false;
};

struct Stats {
    int found = 0;
    int aimed = 0;
    int seen = 0;
    int clicks = 0;
    int left = 0;
    bool moved = false;
    bool stuck = false;
    bool blocks = true;
};

constexpr double kEyeHeight = 1.62;
constexpr double kDegrees = 180.0 / 3.14159265358979323846;
constexpr double kInset = 0.001;
constexpr double kReach = 4.5;
constexpr double kOnFace = 0.01;
constexpr float kSpread = 0.25f;
constexpr auto kStuck = std::chrono::seconds(3);
constexpr int kFallScan = 4;
constexpr auto kRetry = std::chrono::milliseconds(300);
constexpr float kSlack = 2.0f;
constexpr double kFit = 0.19;
const Dir kDirs[] = {{1, 1}, {0, 1}, {0, -1}, {2, 1}, {2, -1}, {1, -1}};

bool running = false;
bool centering = false;
bool jumping = false;
bool has_aim = false;
int start_slot = -1;
int last_left = 0;
Shape shape;
std::vector<Cell> plan;
Cell step;
Cell aimed;
float jitter[2] = {};
Pacer pace;
Clock::time_point progress;
Stats stats;
Cell clicked;
Clock::time_point clicked_at;

Shape occupied(const double min[3], const double max[3]) {
    Shape out;

    for(int k = 0; k < 3; k++) {
        out.lo[k] = static_cast<int>(std::floor(min[k] + kInset));
        out.hi[k] = static_cast<int>(std::floor(max[k] - kInset));
    }

    return out;
}

Shape column_of(const double min[3], const double max[3]) {
    Shape out = occupied(min, max);

    for(int k = 0; k < 3; k += 2) {
        out.lo[k] = static_cast<int>(std::floor((min[k] + max[k]) / 2.0));
        out.hi[k] = out.lo[k];
    }

    return out;
}

bool same_columns(const Shape& a, const Shape& b) {
    return a.lo[0] == b.lo[0] && a.hi[0] == b.hi[0] && a.lo[2] == b.lo[2] && a.hi[2] == b.hi[2];
}

void ring(const Shape& s, int y, std::vector<Cell>& out) {
    for(int x = s.lo[0]; x <= s.hi[0]; x++) {
        out.push_back({x, y, s.lo[2] - 1});
        out.push_back({x, y, s.hi[2] + 1});
    }

    for(int z = s.lo[2]; z <= s.hi[2]; z++) {
        out.push_back({s.lo[0] - 1, y, z});
        out.push_back({s.hi[0] + 1, y, z});
    }
}

std::vector<Cell> build_plan(const Shape& s) {
    std::vector<Cell> out;
    int roof = s.hi[1] + 1;

    for(int y = s.lo[1]; y <= s.hi[1]; y++) {
        ring(s, y, out);
    }

    for(int x = s.lo[0]; x <= s.hi[0]; x++) {
        for(int z = s.lo[2]; z <= s.hi[2]; z++) {
            out.push_back({x, roof, z});
        }
    }

    return out;
}

bool intersects(const Cell& cell, const double min[3], const double max[3]) {
    for(int k = 0; k < 3; k++) {
        if(cell[k] >= max[k] - kInset || cell[k] + 1.0 <= min[k] + kInset) {
            return false;
        }
    }

    return true;
}

double face_plane(const Face& face) {
    return face.support[face.axis] + (face.side > 0 ? 1.0 : 0.0);
}

void face_point(const Face& face, const float spread[2], double out[3]) {
    int idx = 0;

    for(int k = 0; k < 3; k++) {
        bool across = k != face.axis;
        out[k] = across ? face.target[k] + 0.5 + spread[idx] : face_plane(face);
        idx += across ? 1 : 0;
    }
}

double distance(const double a[3], const double b[3]) {
    double sum = 0.0;

    for(int k = 0; k < 3; k++) {
        sum += (a[k] - b[k]) * (a[k] - b[k]);
    }

    return std::sqrt(sum);
}

bool usable_face(JNIEnv* env, jobject self, jobject world, const Face& face, const double eye[3]) {
    double point[3];
    face_point(face, jitter, point);
    bool facing = (eye[face.axis] - face_plane(face)) * face.side > kInset;

    return facing && distance(eye, point) <= kReach && edge::solid(env, self, world, face.support.data());
}

bool face_for(JNIEnv* env, jobject self, jobject world, const Cell& target, const double eye[3], Face& out) {
    for(const Dir& dir : kDirs) {
        Face face = {target, target, dir.axis, dir.side};
        face.support[dir.axis] -= dir.side;

        if(usable_face(env, self, world, face, eye)) {
            out = face;
            return true;
        }
    }

    return false;
}

bool open_cell(JNIEnv* env, jobject self, jobject world, const Cell& cell, const double min[3], const double max[3]) {
    return !intersects(cell, min, max) && !edge::solid(env, self, world, cell.data());
}

int remaining(JNIEnv* env, jobject self, jobject world) {
    int left = 0;

    for(const Cell& cell : plan) {
        left += edge::solid(env, self, world, cell.data()) ? 0 : 1;
    }

    return left;
}

bool stalled(int left) {
    Clock::time_point now = Clock::now();

    if(left < last_left) {
        progress = now;
    }

    last_left = left;

    return now - progress > kStuck;
}

bool hold_block(JNIEnv* env, jobject self) {
    int slot = player::held_slot(env, self);
    int count = 0;
    jobject stack = player::hotbar_stack(env, self, slot);
    bool ready = items::placeable(env, stack, count);
    jni_util::drop(env, {stack});
    int next = ready ? slot : items::block_slot(env, self, slot);

    if(next >= 0 && next != slot) {
        player::select_slot(env, self, next);
    }

    return next >= 0;
}

void press_jump(JNIEnv* env, bool want) {
    Input& input = Input::instance();
    jobject key = input.keybind("key.jump");

    if(want && key) {
        input.set_keybind_down(env, key, true);
        jumping = true;
        return;
    }

    if(jumping) {
        input.release_keybind(env, "key.jump");
    }

    jumping = false;
}

void angles_to(const double eye[3], const double point[3], float& yaw, float& pitch) {
    double dx = point[0] - eye[0];
    double dy = point[1] - eye[1];
    double dz = point[2] - eye[2];
    double flat = std::sqrt(dx * dx + dz * dz);
    yaw = static_cast<float>(std::atan2(dz, dx) * kDegrees - 90.0);
    pitch = static_cast<float>(-std::atan2(dy, flat) * kDegrees);
}

bool locked(const Cell& cell) {
    return cell == clicked && Clock::now() - clicked_at < kRetry;
}

float turn_cost(const Scene& scene, const Face& face) {
    const float center[2] = {0.0f, 0.0f};
    double point[3];
    float yaw = 0.0f;
    float pitch = 0.0f;
    face_point(face, center, point);
    angles_to(scene.eye, point, yaw, pitch);

    return std::fabs(rotation::wrap(yaw - scene.from[0])) + std::fabs(pitch - scene.from[1]);
}

void consider(const Scene& scene, const Cell& cell, Pick& best) {
    Face face;
    bool open = open_cell(scene.env, scene.self, scene.world, cell, scene.box[0], scene.box[1]);

    if(!open || !face_for(scene.env, scene.self, scene.world, cell, scene.eye, face)) {
        return;
    }

    float cost = locked(cell) ? -1.0f : turn_cost(scene, face);

    if(cost < best.cost) {
        best = {face, cost, true};
    }
}

bool pick_face(const Scene& scene, Face& out) {
    Pick best;

    for(const Cell& cell : plan) {
        consider(scene, cell, best);
    }

    if(!best.ok) {
        consider(scene, step, best);
    }

    out = best.face;

    return best.ok;
}

void aim_at(JNIEnv* env, Module& module, jobject self, const Face& face, const double eye[3]) {
    if(!has_aim || face.target != aimed) {
        jitter[0] = random_between(-kSpread, kSpread);
        jitter[1] = random_between(-kSpread, kSpread);
        aimed = face.target;
        has_aim = true;
    }

    double point[3];
    float yaw = 0.0f;
    float pitch = 0.0f;
    face_point(face, jitter, point);
    angles_to(eye, point, yaw, pitch);
    float speed = module.setting("Rotation Speed")->float_val;
    stats.aimed += rotation::aim(env, self, yaw, pitch, speed, speed, rotation::kPlace) ? 1 : 0;
}

bool within_face(const Face& face, const double hit[3]) {
    for(int k = 0; k < 3; k++) {
        bool on_plane = k == face.axis && std::fabs(hit[k] - face_plane(face)) < kOnFace;
        bool across = k != face.axis && hit[k] >= face.support[k] - kOnFace && hit[k] <= face.support[k] + 1.0 + kOnFace;

        if(!on_plane && !across) {
            return false;
        }
    }

    return true;
}

bool looking_at(const Face& face, const double eye[3]) {
    double yaw = rotation::sent_yaw() / kDegrees;
    double pitch = rotation::sent_pitch() / kDegrees;
    double dir[3] = {-std::sin(yaw) * std::cos(pitch), -std::sin(pitch), std::cos(yaw) * std::cos(pitch)};

    if(!rotation::active() || std::fabs(dir[face.axis]) < kInset) {
        return false;
    }

    double t = (face_plane(face) - eye[face.axis]) / dir[face.axis];
    double hit[3];

    for(int k = 0; k < 3; k++) {
        hit[k] = eye[k] + dir[k] * t;
    }

    return t > 0.0 && t <= kReach && within_face(face, hit);
}

void facing(JNIEnv* env, jobject self, float out[2]) {
    const player::Rotations* rot = player::rotations(env, self);
    bool live = rotation::active() || !rot;
    out[0] = live ? rotation::sent_yaw() : env->GetFloatField(self, rot->fids[player::Yaw]);
    out[1] = live ? rotation::sent_pitch() : env->GetFloatField(self, rot->fids[player::Pitch]);
}

void center(JNIEnv* env, const double box[2][3], float yaw) {
    double off[2];
    off[0] = (box[0][0] + box[1][0]) / 2.0 - (shape.lo[0] + 0.5);
    off[1] = (box[0][2] + box[1][2]) / 2.0 - (shape.lo[2] + 0.5);
    double dir[2] = {std::fabs(off[0]) > kFit ? -off[0] : 0.0, std::fabs(off[1]) > kFit ? -off[1] : 0.0};

    if(dir[0] != 0.0 || dir[1] != 0.0) {
        rotation::walk(env, dir, yaw);
        centering = true;
        return;
    }

    if(centering) {
        rotation::stop_walk(env);
    }

    centering = false;
}

void place_next(JNIEnv* env, Module& module, jobject self, jobject world, const double box[2][3]) {
    double eye[3] = {(box[0][0] + box[1][0]) / 2.0, box[0][1] + kEyeHeight, (box[0][2] + box[1][2]) / 2.0};
    Scene scene = {env, self, world, box, eye, {}};
    facing(env, self, scene.from);
    center(env, box, scene.from[0]);
    Face face;
    bool found = pick_face(scene, face);
    press_jump(env, !found && !centering && player::on_ground(env, self));

    if(!found) {
        rotation::hold();
        return;
    }

    stats.found++;
    aim_at(env, module, self, face, eye);
    jobject use = Input::instance().keybind("key.use");
    bool on_target = looking_at(face, eye) && rotation::gap() < kSlack;
    stats.seen += on_target ? 1 : 0;

    Clock::time_point now = Clock::now();
    bool retry = face.target != clicked || now - clicked_at > kRetry;

    if(use && retry && pace.due() && on_target) {
        stats.clicks++;
        clicked = face.target;
        clicked_at = now;
        Input::instance().click_keybind(env, use);
        Input::instance().release_keybind(env, "key.use");
        pace.schedule(*module.setting("Place Delay"));
    }
}

bool floor_under(JNIEnv* env, jobject self, jobject world, const Shape& s, int y) {
    int wide = s.hi[0] - s.lo[0] + 1;
    int cells = wide * (s.hi[2] - s.lo[2] + 1);

    for(int idx = 0; idx < cells; idx++) {
        Cell below = {s.lo[0] + idx % wide, y - 1, s.lo[2] + idx / wide};

        if(edge::solid(env, self, world, below.data())) {
            return true;
        }
    }

    return false;
}

void land(JNIEnv* env, jobject self, Shape& s) {
    jobject world = player::world(env);
    bool airborne = world && !player::on_ground(env, self);

    for(int drop = 0; airborne && drop < kFallScan; drop++) {
        if(floor_under(env, self, world, s, s.lo[1] - drop)) {
            s.lo[1] -= drop;
            s.hi[1] = s.lo[1] + 1;
            break;
        }
    }

    jni_util::drop(env, {world});
}

void begin(JNIEnv* env, jobject self) {
    double min[3];
    double max[3];

    if(!player::bounds(env, self, min, max)) {
        return;
    }

    shape = column_of(min, max);
    land(env, self, shape);
    plan = build_plan(shape);
    step = {shape.lo[0] - 1, shape.hi[1] + 1, shape.lo[2]};
    start_slot = player::held_slot(env, self);
    last_left = static_cast<int>(plan.size()) + 1;
    progress = Clock::now();
    has_aim = false;
    running = true;
    stats = Stats();
    clicked = {0, -1000, 0};
}

void drop_clicks(JNIEnv* env) {
    Input& input = Input::instance();
    jobject use = input.keybind("key.use");

    if(use) {
        input.clear_presses(env, use);
        input.release_keybind(env, "key.use");
    }
}

void stop(JNIEnv* env, jobject self) {
    wraith_log << "[Wraith] Block In: stopped left=" << stats.left << " moved=" << stats.moved << " stuck=" << stats.stuck
               << " blocks=" << stats.blocks << " found=" << stats.found << " aimed=" << stats.aimed << " seen=" << stats.seen
               << " clicks=" << stats.clicks << " plan=" << plan.size() << std::endl;
    running = false;
    has_aim = false;
    press_jump(env, false);
    drop_clicks(env);

    if(centering) {
        rotation::stop_walk(env);
    }

    centering = false;

    if(self && start_slot >= 0 && player::held_slot(env, self) != start_slot) {
        player::select_slot(env, self, start_slot);
    }

    start_slot = -1;
}

bool work(JNIEnv* env, Module& module, jobject self) {
    jobject world = player::world(env);
    double box[2][3];
    bool placed = world && player::bounds(env, self, box[0], box[1]) && same_columns(column_of(box[0], box[1]), shape);
    int left = placed ? remaining(env, self, world) : 0;
    bool stuck = left > 0 && stalled(left);
    bool blocks = left > 0 && !stuck && hold_block(env, self);
    bool alive = blocks;
    stats.left = left;
    stats.moved = !placed;
    stats.stuck = stuck;
    stats.blocks = blocks || left == 0 || stuck;

    if(alive) {
        place_next(env, module, self, world, box);
    }

    jni_util::drop(env, {world});

    return alive;
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject self = Game::instance().local_player(env);

    if(!module.enabled || !self) {
        if(running) {
            stop(env, self);
        }

        jni_util::drop(env, {self});
        return;
    }

    if(!running) {
        begin(env, self);
    }

    if(running && !playing) {
        press_jump(env, false);
    }

    if(running && playing && !work(env, module, self)) {
        module.enabled = false;
        stop(env, self);
    }

    jni_util::drop(env, {self});
}
}
}
