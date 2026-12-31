#include "../module.h"
#include "../rotation.h"
#include "../../core/log.h"
#include "../../input/input.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/player.h"
#include "../movement/edge.h"
#include "pacer.h"
#include "placing.h"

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

using placing::Cell;
using placing::Face;
using Clock = std::chrono::steady_clock;

struct Shape {
    int lo[3];
    int hi[3];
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

constexpr float kSpread = 0.25f;
constexpr auto kStuck = std::chrono::seconds(3);
constexpr int kFallScan = 4;
constexpr auto kRetry = std::chrono::milliseconds(300);
constexpr float kSlack = 2.0f;
constexpr double kFit = 0.19;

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
        out.lo[k] = static_cast<int>(std::floor(min[k] + placing::kInset));
        out.hi[k] = static_cast<int>(std::floor(max[k] - placing::kInset));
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

bool face_for(JNIEnv* env, jobject self, jobject world, const Cell& target, const double eye[3], Face& out) {
    for(const placing::Dir& dir : placing::kDirs) {
        Face face = placing::face_on(target, dir);

        if(placing::usable_face(env, self, world, face, jitter, eye)) {
            out = face;
            return true;
        }
    }

    return false;
}

bool open_cell(JNIEnv* env, jobject self, jobject world, const Cell& cell, const double min[3], const double max[3]) {
    return !placing::intersects(cell, min, max) && !edge::solid(env, self, world, cell.data());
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

bool locked(const Cell& cell) {
    return cell == clicked && Clock::now() - clicked_at < kRetry;
}

void consider(const Scene& scene, const Cell& cell, Pick& best) {
    Face face;
    bool open = open_cell(scene.env, scene.self, scene.world, cell, scene.box[0], scene.box[1]);

    if(!open || !face_for(scene.env, scene.self, scene.world, cell, scene.eye, face)) {
        return;
    }

    const float center[2] = {0.0f, 0.0f};
    float cost = locked(cell) ? -1.0f : placing::turn_cost(face, center, scene.eye, scene.from);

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
    placing::face_point(face, jitter, point);
    rotation::angles_to(eye, point, yaw, pitch);
    float speed = module.setting("Rotation Speed")->float_val;
    stats.aimed += rotation::aim(env, self, yaw, pitch, speed, speed, rotation::kPlace) ? 1 : 0;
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
    double eye[3] = {(box[0][0] + box[1][0]) / 2.0, box[0][1] + placing::kEyeHeight, (box[0][2] + box[1][2]) / 2.0};
    Scene scene = {env, self, world, box, eye, {}};
    placing::facing(env, self, scene.from);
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
    bool on_target = placing::looking_at(face, eye) && rotation::gap() < kSlack;
    stats.seen += on_target ? 1 : 0;

    Clock::time_point now = Clock::now();
    bool retry = face.target != clicked || now - clicked_at > kRetry;

    if(retry && pace.due() && on_target) {
        stats.clicks++;
        clicked = face.target;
        clicked_at = now;
        placing::click(env);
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

void stop(JNIEnv* env, jobject self) {
    wraith_log << "[Wraith] Block In: stopped left=" << stats.left << " moved=" << stats.moved << " stuck=" << stats.stuck
               << " blocks=" << stats.blocks << " found=" << stats.found << " aimed=" << stats.aimed << " seen=" << stats.seen
               << " clicks=" << stats.clicks << " plan=" << plan.size() << std::endl;
    running = false;
    has_aim = false;
    press_jump(env, false);
    placing::drop_clicks(env);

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
    bool blocks = left > 0 && !stuck && placing::hold_block(env, self);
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
