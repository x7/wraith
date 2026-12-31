#include "../module.h"
#include "../rotation.h"
#include "../../core/log.h"
#include "../../input/input.h"
#include "../../jni/chunks.h"
#include "../../jni/click_lock.h"
#include "../../jni/game.h"
#include "../../jni/jni_util.h"
#include "../../jni/move_input.h"
#include "../../jni/own_sprint.h"
#include "../../jni/player.h"
#include "../../jni/sprint_zoom.h"
#include "../../jni/world_render.h"
#include "../movement/edge.h"
#include "pacer.h"
#include "placing.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace wraith {
namespace {
void update(JNIEnv* env, Module& module, bool playing);

Module create() {
    Module module;
    module.name = "Clutch";
    module.category = "Utility";
    module.description = "Places blocks under you when you're about to fall";
    module.settings.push_back(make_mode("Mode", {"Any Fall", "Void"}));
    Setting distance = make_slider("Fall Distance", 6.0f, 3.0f, 30.0f, 1.0f);
    distance.suffix = " blocks";
    distance.visible_if = "Mode";
    distance.visible_mode = 0;
    Setting speed = make_slider("Rotation Speed", 90.0f, 10.0f, 100.0f, 1.0f);
    speed.suffix = "%";
    Setting fov = make_slider("FOV", 360.0f, 0.0f, 360.0f, 5.0f);
    fov.suffix = "°";
    module.settings.push_back(distance);
    module.settings.push_back(speed);
    module.settings.push_back(fov);
    module.settings.push_back(make_range("CPS", 12.0f, 20.0f, 12.0f, 20.0f));
    module.settings.push_back(make_toggle("Stay Level", false));
    module.update = update;

    return module;
}

RegisterModule registration(create);

using placing::Cell;
using placing::Face;

enum class Mode {
    AnyFall,
    Void
};

struct Motion {
    double feet[3] = {};
    double speed[3] = {};
    double push[3] = {};
    double slip = 0.0;
    bool ground = false;
};

struct Step {
    double feet[3];
    double from_y;
};

struct Plan {
    Face face;
    Cell cell = {};
    double eye[3] = {};
    int ready = 0;
    float spread[2] = {};
    float turn = 0.0f;
    double cost = 0.0;
    int blocks = 0;
    bool ok = false;
};

struct Layers {
    int lowest;
    int highest;
    size_t soon;

    bool has(const Cell& cell) const {
        return cell[1] >= lowest && cell[1] <= highest;
    }
};

struct Route {
    int search = 0;
    int blocks = 0;
    double time = 0.0;
    int start = 0;
};

constexpr double kDegrees = 180.0 / 3.14159265358979323846;
constexpr double kGravity = 0.08;
constexpr double kDrag = 0.98;
constexpr double kAirSlip = 0.91;
constexpr double kGroundSlip = 0.546;
constexpr double kMaxPush = 0.03;
constexpr double kAirPush = 0.2;
constexpr double kSteady = 0.02;
constexpr double kHalfWidth = 0.3;
constexpr double kFirmHalf = 0.26;
constexpr double kHeight = 1.8;
constexpr double kFoothold = 0.27;
constexpr double kSneakDrop = 0.08;
constexpr double kSightStep = 0.05;
constexpr double kNearby = 5.0;
constexpr float kFaceSpread = 0.35f;
constexpr float kAimSpread = 0.25f;
constexpr double kBlockTicks = 1.5;
constexpr double kTicksPerSecond = 20.0;
constexpr int kSpan = 40;
constexpr int kArm = 5;
constexpr int kMaxBlocks = 16;
constexpr size_t kFallTicks = 130;
constexpr size_t kPlanTicks = 30;
constexpr size_t kSoonTicks = 4;
constexpr size_t kLevelTicks = 9;
constexpr int kMissedTicks = 3;
constexpr int kUnsteadyTicks = 5;
constexpr int kJumpTicks = 2;
constexpr double kNextDrop = 2.0;
constexpr double kNoGround = 1000.0;
constexpr double kTouch = 0.05;
constexpr int kWalkTicks = 8;
constexpr double kTurnWeight = 0.02;
constexpr double kKeepTarget = 1.0;
constexpr double kKeepRoute = 0.5;
constexpr double kClimb = 1.0;
constexpr double kRushTicks = 0.0;
constexpr int kStandMs = 800;
constexpr int kEchoMs = 1000;
constexpr int kReadyMs = 300;
constexpr double kLateCost = 3.0;
constexpr int kLostTicks = 3;
constexpr int kTapTicks = 1;
constexpr int kChain = 2;
constexpr double kLeapRise = 0.3;
constexpr double kKeyPush = 0.0196;
constexpr double kSlow = 0.15;
constexpr rotation::Feel kSnap = {450.0f, 5400.0f};
constexpr float kSneakSlow = 0.3f;
constexpr float kSquare = 15.0f;
constexpr float kSprintable = 60.0f;
constexpr float kTurned = 20.0f;
constexpr int kSquareTicks = 4;
constexpr double kHopLength = 3.7;
constexpr double kHopSeconds = 0.45;
constexpr int kPoints = 9;
constexpr int kShifts = 3;
constexpr float kEdgeCost = 60.0f;
constexpr float kKeyAngle = 45.0f;
constexpr float kDriftCost = 3.0f;
const std::vector<int> kOpensOnClick = {
    23, 25, 26, 54, 58, 61, 62, 64, 69, 77, 84, 92, 93, 94, 96, 107, 116, 117, 122, 130, 137, 138, 143,
    145, 146, 149, 150, 151, 154, 158, 178, 183, 184, 185, 186, 187, 193, 194, 195, 196, 197,
};

class Surroundings {
public:
    void look(JNIEnv* new_env, jobject new_self, jobject new_world, const double feet[3]) {
        env = new_env;
        self = new_self;
        world = new_world;
        known.fill(0);
        columns.clear();

        for(int k = 0; k < 3; k++) {
            corner[k] = static_cast<int>(std::floor(feet[k])) - kSpan / 2;
        }
    }

    int index(const Cell& cell) const {
        int idx = 0;

        for(int k = 0; k < 3; k++) {
            int offset = cell[k] - corner[k];

            if(offset < 0 || offset >= kSpan) {
                return -1;
            }

            idx = idx * kSpan + offset;
        }

        return idx;
    }

    bool solid(const Cell& cell) {
        int idx = index(cell);

        if(idx >= 0 && known[idx]) {
            return known[idx] == 2;
        }

        bool filled = !empty(cell) && edge::solid(env, self, world, cell.data());

        if(idx >= 0) {
            known[idx] = filled ? 2 : 1;
        }

        return filled;
    }

    bool opens_on_click(const Cell& cell) {
        int id = chunks::ready(env) ? block_id(cell) : 0;

        return std::find(kOpensOnClick.begin(), kOpensOnClick.end(), id) != kOpensOnClick.end();
    }

    bool filled(const double min[3], const double max[3]) const {
        return edge::space(env, self, world, min, max) == edge::Space::Filled;
    }

private:
    int block_id(const Cell& cell) {
        return chunks::block_id(chunks::block_at(env, world, columns, cell[0], cell[1], cell[2]));
    }

    bool empty(const Cell& cell) {
        return chunks::ready(env) && block_id(cell) == 0;
    }

    JNIEnv* env = nullptr;
    jobject self = nullptr;
    jobject world = nullptr;
    int corner[3] = {};
    std::array<char, kSpan * kSpan * kSpan> known = {};
    chunks::ColumnCache columns;
};

Surroundings around;
std::vector<Step> steps;
std::array<Route, kSpan * kSpan * kSpan> route;
std::vector<Plan> starts;
std::vector<Cell> queue;
int search = 0;
Pacer pace;
Plan plan;
Cell target = {};
bool active = false;
bool clicked = false;
bool knocked = false;
bool safe = false;
bool was_grounded = false;
bool standing = false;
Pacer stand;
Pacer echo;
Pacer combo;
double click_ticks = 1.0;
int start_slot = -1;
int unsteady = 0;
int air_ticks = 0;
int lost_ticks = 0;
bool slipping = false;
bool slipped = false;
bool reported = false;
bool forward = false;
bool hopping = false;
bool pressed = false;
int leaps = 0;
bool tapped = false;
bool stalled = false;
int ground_ticks = 0;
bool shaky = false;
bool returning = false;
bool jump_waits = false;
bool jump_owed = false;
bool input_locked = false;
bool sprint_held = false;
bool ran = false;
bool keeps_up = true;
bool bracing = false;
bool steering = false;
float view_yaw = 0.0f;
double view_ahead[2] = {};
double view_edge = -1.0;
int placed = 0;
double ground_y = kNoGround;
double peak_y = 0.0;
double last_position[3] = {};
double last_delta[3] = {};
double last_slip = kAirSlip;
float look[2] = {};
bool had_sprint = false;
bool sprint_down = false;

bool body_blocked(const double feet[3], double bottom, double top, double half = kHalfWidth) {
    double min[3] = {feet[0] - half + placing::kInset, feet[1] + bottom, feet[2] - half + placing::kInset};
    double max[3] = {feet[0] + half - placing::kInset, feet[1] + top, feet[2] + half - placing::kInset};

    return around.filled(min, max);
}

double brake_on(const Motion& move, int axis) {
    double speed = std::hypot(move.speed[0], move.speed[2]);

    return speed > kSlow ? -move.speed[axis] / speed * kKeyPush : 0.0;
}

double push_on(const Motion& move, int axis) {
    if(!move.ground) {
        return bracing ? brake_on(move, axis) : move.push[axis];
    }

    return active ? move.push[axis] / kAirPush : 0.0;
}

void drift(Motion& move, int axis, double push) {
    move.speed[axis] = move.speed[axis] * move.slip + push;
    double next[3] = {move.feet[0], move.feet[1], move.feet[2]};
    next[axis] += move.speed[axis];

    if(body_blocked(next, placing::kInset, kHeight)) {
        move.speed[axis] = 0.0;
        return;
    }

    move.feet[axis] = next[axis];
}

bool firm(const Motion& move, double depth) {
    double glide = pressed ? 0.0 : 1.0;
    const double next[3] = {move.feet[0] + move.speed[0] * glide, move.feet[1], move.feet[2] + move.speed[2] * glide};

    return body_blocked(move.feet, depth, -placing::kInset, kFirmHalf) && body_blocked(next, depth, -placing::kInset);
}

bool lands(Motion move, double lowest) {
    steps.clear();
    shaky = false;
    int walked = 0;
    double depth = -kTouch;

    if(hopping && move.ground && keeps_up) {
        return true;
    }

    for(size_t tick = 0; tick < kFallTicks && move.feet[1] > lowest; tick++) {
        move.speed[1] = walked > 0 ? 0.0 : move.speed[1];
        move.speed[1] = (move.speed[1] - kGravity) * kDrag;
        depth = walked > 0 ? depth : std::min(move.speed[1], 0.0) - kTouch;
        bool touching = move.speed[1] < 0.0 && body_blocked(move.feet, depth, -placing::kInset);
        double from_y = move.feet[1];

        if(touching && hopping) {
            shaky = !steps.empty() && !firm(move, depth);
            return true;
        }

        if(!touching) {
            move.feet[1] += move.speed[1];
            steps.push_back({{move.feet[0], move.feet[1], move.feet[2]}, from_y});
        }

        drift(move, 0, push_on(move, 0));
        drift(move, 2, push_on(move, 2));
        move.slip = move.ground ? kGroundSlip : kAirSlip;
        move.ground = touching;
        walked = touching ? walked + 1 : 0;

        if(walked >= kWalkTicks) {
            return body_blocked(move.feet, depth, -placing::kInset);
        }
    }

    return false;
}

void eye_at(const double feet[3], double height, double out[3]) {
    out[0] = feet[0];
    out[1] = feet[1] + height;
    out[2] = feet[2];
}

bool on_screen(const double eye[3], const double point[3]) {
    double dx = point[0] - eye[0];
    double dz = point[2] - eye[2];

    return dx * view_ahead[0] + dz * view_ahead[1] >= std::sqrt(dx * dx + dz * dz) * view_edge - placing::kInset;
}

bool can_aim(const Face& face, const double eye[3], const float spread[2]) {
    double point[3];
    placing::face_point(face, spread, point);

    return placing::distance(eye, point) <= placing::kReach && on_screen(eye, point);
}

bool shift_on_screen(const Face& face, const double eye[3], float spread[2]) {
    for(int idx = 0; idx < kShifts * kShifts; idx++) {
        const float moved[2] = {(idx % kShifts - 1) * kFaceSpread, (idx / kShifts - 1) * kFaceSpread};

        if(can_aim(face, eye, moved)) {
            std::copy(moved, moved + 2, spread);
            return true;
        }
    }

    return false;
}

bool in_view(const Face& face, const double eye[3], float spread[2]) {
    int idx = 0;

    for(int k = 0; k < 3; k++) {
        if(k != face.axis) {
            spread[idx++] = std::clamp(static_cast<float>(eye[k] - face.target[k] - 0.5), -kFaceSpread, kFaceSpread);
        }
    }

    double point[3];
    placing::face_point(face, spread, point);
    bool facing = (eye[face.axis] - placing::face_plane(face)) * face.side > placing::kInset;

    if(!facing || placing::distance(eye, point) > placing::kReach) {
        return false;
    }

    return on_screen(eye, point) || shift_on_screen(face, eye, spread);
}

bool clear_sight(const double point[3], const double eye[3]) {
    double length = placing::distance(eye, point);

    for(double gone = 0.0; gone < length - kSightStep; gone += kSightStep) {
        Cell cell;

        for(int k = 0; k < 3; k++) {
            cell[k] = static_cast<int>(std::floor(eye[k] + (point[k] - eye[k]) * gone / length));
        }

        if(around.solid(cell)) {
            return false;
        }
    }

    return true;
}

bool usable(const Face& face, const double eye[3], float spread[2]) {
    if(!in_view(face, eye, spread) || !around.solid(face.support) || around.opens_on_click(face.support)) {
        return false;
    }

    float nearest[2];
    double point[3];
    placing::nearest_spread(face, eye, look, kAimSpread, nearest);
    placing::face_point(face, nearest, point);

    if(can_aim(face, eye, nearest) && clear_sight(point, eye)) {
        std::copy(nearest, nearest + 2, spread);
        return true;
    }

    placing::face_point(face, spread, point);

    return clear_sight(point, eye);
}

bool can_start(const Cell& cell, const double eye[3], Plan& out) {
    bool found = false;

    for(const placing::Dir& dir : placing::kDirs) {
        Plan option;
        option.face = placing::face_on(cell, dir);

        if(!usable(option.face, eye, option.spread)) {
            continue;
        }

        option.turn = placing::turn_cost(option.face, option.spread, eye, look);
        std::copy(eye, eye + 3, option.eye);
        out = !found || option.turn < out.turn ? option : out;
        found = true;
    }

    return found;
}

bool can_start_soon(const Cell& cell, const double eye[3], double eye_height, size_t soon, Plan& out) {
    if(can_start(cell, eye, out)) {
        return true;
    }

    for(size_t idx = 0; idx < std::min(steps.size(), soon); idx++) {
        double later[3];
        eye_at(steps[idx].feet, eye_height, later);

        if(can_start(cell, later, out)) {
            out.ready = static_cast<int>(idx) + 1;
            return true;
        }
    }

    return false;
}

int first_view(const Face& face, const double eye[3], double eye_height, double from) {
    float spread[2];

    if(from <= 0.0 && in_view(face, eye, spread)) {
        return 0;
    }

    for(size_t tick = static_cast<size_t>(std::max(std::ceil(from), 0.0)); tick < std::min(steps.size(), kPlanTicks); tick++) {
        const double start[3] = {steps[tick].feet[0], steps[tick].from_y, steps[tick].feet[2]};
        double later[3];
        eye_at(start, eye_height, later);

        if(in_view(face, later, spread)) {
            return static_cast<int>(tick);
        }
    }

    return -1;
}

bool visit(const Cell& cell, const double box[2][3]) {
    int idx = around.index(cell);

    if(idx < 0 || route[idx].search == search) {
        return false;
    }

    route[idx].search = search;
    route[idx].blocks = 0;

    return !placing::intersects(cell, box[0], box[1]) && !around.solid(cell);
}

double start_cost(const Plan& start) {
    double point[3];
    placing::face_point(start.face, start.spread, point);
    const Step& end = steps[std::min(steps.size(), kPlanTicks) - 1];
    double left = std::hypot(end.feet[0] - point[0], end.feet[2] - point[2]);
    double kept = start.cell == target ? kKeepTarget : 0.0;

    return placing::distance(start.eye, point) + left + start.turn * kTurnWeight - kept;
}

void consider_start(const Cell& cell, const Layers& layers, const double box[2][3], const double eye[3], double eye_height) {
    Plan start;

    if(!visit(cell, box) || !can_start_soon(cell, eye, eye_height, layers.soon, start)) {
        return;
    }

    start.cell = cell;
    start.cost = start_cost(start);
    starts.push_back(start);
}

void find_starts(const Layers& layers, const double box[2][3], const double eye[3], double eye_height) {
    int width = 2 * kArm + 1;

    for(int idx = 0; idx < width * width * width; idx++) {
        Cell support = {idx % width, idx / width % width, idx / width / width};

        for(int k = 0; k < 3; k++) {
            support[k] += static_cast<int>(std::floor(eye[k])) - kArm;
        }

        for(const placing::Dir& dir : placing::kDirs) {
            Cell cell = support;
            cell[dir.axis] += dir.side;

            if(layers.has(cell) && around.solid(support)) {
                consider_start(cell, layers, box, eye, eye_height);
            }
        }
    }

    std::sort(starts.begin(), starts.end(), [](const Plan& a, const Plan& b) {
        return a.cost < b.cost;
    });
}

void queue_starts(double block_ticks) {
    search++;

    for(size_t idx = 0; idx < starts.size(); idx++) {
        const Cell& cell = starts[idx].cell;
        route[around.index(cell)] = {search, 1, std::max<double>(starts[idx].ready, block_ticks), static_cast<int>(idx)};
        queue.push_back(cell);
    }
}

void extend(const Cell& from, const Layers& layers, double block_ticks, const double box[2][3], const double eye[3], double eye_height) {
    Route parent = route[around.index(from)];

    for(const placing::Dir& dir : placing::kDirs) {
        Cell cell = from;
        cell[dir.axis] += dir.side;
        int seen = layers.has(cell) ? first_view(placing::face_on(cell, dir), eye, eye_height, parent.time + block_ticks) : -1;

        if(seen >= 0 && visit(cell, box)) {
            route[around.index(cell)] = {search, parent.blocks + 1, std::max(parent.time + block_ticks, static_cast<double>(seen)), parent.start};
            queue.push_back(cell);
        }
    }
}

int highest_layer(double feet_y) {
    double top = feet_y;

    for(const Step& step : steps) {
        top = std::max(top, step.from_y);
    }

    return static_cast<int>(std::floor(top + placing::kInset)) - 1;
}

void map_routes(const Layers& layers, double block_ticks, const double box[2][3], const double eye[3], double eye_height) {
    search++;
    starts.clear();
    queue.clear();
    find_starts(layers, box, eye, eye_height);
    queue_starts(block_ticks);

    for(size_t idx = 0; idx < queue.size(); idx++) {
        Cell cell = queue[idx];

        if(route[around.index(cell)].blocks < kMaxBlocks) {
            extend(cell, layers, block_ticks, box, eye, eye_height);
        }
    }
}

void consider_layer(size_t tick, int layer, Plan& best) {
    const double offsets[5][2] = {{0.0, 0.0}, {-kFoothold, -kFoothold}, {-kFoothold, kFoothold}, {kFoothold, -kFoothold}, {kFoothold, kFoothold}};
    const Step& landing = steps[tick];

    for(const double* offset : offsets) {
        Cell goal = {static_cast<int>(std::floor(landing.feet[0] + offset[0])), layer, static_cast<int>(std::floor(landing.feet[2] + offset[1]))};
        int idx = around.index(goal);
        bool reachable = idx >= 0 && route[idx].search == search && route[idx].blocks > 0;

        if(!reachable || route[idx].time > static_cast<double>(tick)) {
            continue;
        }

        double climb = knocked ? layer * kClimb : 0.0;
        double kept = starts[route[idx].start].cell == target ? kKeepRoute : 0.0;
        double late = std::max((route[idx].blocks - 1) * click_ticks - static_cast<double>(tick), 0.0);
        double cost = route[idx].blocks - climb - kept + late * kLateCost;

        if(!best.ok || cost < best.cost) {
            best = starts[route[idx].start];
            best.blocks = route[idx].blocks;
            best.cost = cost;
            best.ok = true;
        }
    }
}

Plan find_plan() {
    Plan best;

    for(size_t tick = 0; tick < std::min(steps.size(), kPlanTicks); tick++) {
        int top = static_cast<int>(std::floor(steps[tick].from_y + placing::kInset));

        for(int surface = top; surface > steps[tick].feet[1]; surface--) {
            consider_layer(tick, surface - 1, best);
        }
    }

    return best;
}

bool anything_near(const double eye[3]) {
    double min[3];
    double max[3];

    for(int k = 0; k < 3; k++) {
        min[k] = eye[k] - kNearby;
        max[k] = eye[k] + kNearby;
    }

    return around.filled(min, max);
}

bool free_falling(const double delta[3]) {
    double expected = last_delta[1];

    for(int tick = 0; tick < kMissedTicks; tick++) {
        expected = (expected - kGravity) * kDrag;

        if(std::fabs(delta[1] - expected) < kSteady) {
            return true;
        }
    }

    return false;
}

Motion motion_of(const double box[2][3], const double delta[3], bool steady, bool grounded) {
    Motion move;
    move.feet[0] = (box[0][0] + box[1][0]) / 2.0;
    move.feet[1] = box[0][1];
    move.feet[2] = (box[0][2] + box[1][2]) / 2.0;
    move.slip = was_grounded ? kGroundSlip : kAirSlip;
    move.ground = grounded;

    double share = was_grounded ? kAirPush : 1.0;

    for(int k = 0; k < 3; k++) {
        double push = (delta[k] - last_delta[k] * last_slip) * share;
        bool walking = steady && k != 1 && std::fabs(push) < kMaxPush;
        move.speed[k] = delta[k];
        move.push[k] = walking ? push : 0.0;
    }

    return move;
}

void remember(const double position[3], const double delta[3]) {
    std::copy(position, position + 3, last_position);
    std::copy(delta, delta + 3, last_delta);
}

void stop(JNIEnv* env, jobject self) {
    if(!active) {
        return;
    }

    wraith_log << "[Wraith] Clutch: stopped placed=" << placed << " y=" << last_position[1] << " ground=" << (self && player::on_ground(env, self)) << std::endl;
    active = false;
    bracing = false;
    standing = false;
    slipping = false;
    slipped = false;
    clicked = false;
    plan = Plan();
    placing::drop_clicks(env);

    if(self && start_slot >= 0 && player::held_slot(env, self) != start_slot) {
        player::select_slot(env, self, start_slot);
    }

    start_slot = -1;
}

void begin(JNIEnv* env, jobject self) {
    active = true;
    placed = 0;
    slipped = slipping;
    ran = ran || player::sprinting(env, self);
    start_slot = player::held_slot(env, self);
    pace.wait(0);
    wraith_log << "[Wraith] Clutch: started blocks=" << plan.blocks << " knocked=" << knocked << " y=" << last_position[1] << std::endl;
}

void report(const char* reason) {
    if(reported) {
        return;
    }

    reported = true;
    wraith_log << "[Wraith] Clutch: " << reason << " y=" << last_position[1] << std::endl;
}

double eye_height(JNIEnv* env, jobject self) {
    return placing::kEyeHeight - (player::sneaking(env, self) ? kSneakDrop : 0.0);
}

bool walking(JNIEnv* env) {
    for(const char* key : {"key.forward", "key.back", "key.left", "key.right"}) {
        if(Input::instance().held(env, key)) {
            return true;
        }
    }

    return false;
}

float drift_cost(const double eye[3], const double point[3]) {
    float yaw = 0.0f;
    float pitch = 0.0f;
    rotation::angles_to(eye, point, yaw, pitch);

    return steering ? std::fabs(std::remainder(yaw - view_yaw, kKeyAngle)) * kDriftCost : 0.0f;
}

float point_cost(const float spread[2], const double eye[3]) {
    double point[3];
    placing::face_point(plan.face, spread, point);

    if(!can_aim(plan.face, eye, spread) || !clear_sight(point, eye)) {
        return kNoGround;
    }

    float off = std::max(std::fabs(spread[0]), std::fabs(spread[1])) - kAimSpread;

    return placing::turn_cost(plan.face, spread, eye, look) + std::max(off, 0.0f) * kEdgeCost + drift_cost(eye, point);
}

void settle_point(const double now[3]) {
    if(!plan.ok) {
        return;
    }

    const double* eye = plan.ready > 0 ? plan.eye : now;
    float best = point_cost(plan.spread, eye);

    for(int idx = 0; idx < kPoints * kPoints; idx++) {
        const float spread[2] = {(idx % kPoints * 2.0f / (kPoints - 1) - 1.0f) * kFaceSpread, (idx / kPoints * 2.0f / (kPoints - 1) - 1.0f) * kFaceSpread};
        float cost = point_cost(spread, eye);

        if(cost < best) {
            best = cost;
            std::copy(spread, spread + 2, plan.spread);
        }
    }
}

Plan plan_within(const Layers& layers, double block_ticks, const double box[2][3], const double eye[3], double height) {
    map_routes(layers, block_ticks, box, eye, height);
    Plan in_time = find_plan();

    if(in_time.ok) {
        return in_time;
    }

    map_routes(layers, kRushTicks, box, eye, height);

    return find_plan();
}

bool moving_forward(JNIEnv* env, const double delta[3]) {
    double yaw = view_yaw / kDegrees;
    double ahead = delta[2] * std::cos(yaw) - delta[0] * std::sin(yaw);

    return Input::instance().held(env, "key.forward") && ahead > 0.0;
}

bool enough_clicks(Module& module, const double delta[3]) {
    double speed = std::hypot(delta[0], delta[2]);

    if(speed < kSteady) {
        return true;
    }

    double crossed = kHopLength * (std::fabs(delta[0]) + std::fabs(delta[2])) / speed;

    return module.setting("CPS")->float_val * kHopSeconds >= crossed;
}

void choose(Module& module, const double box[2][3], const double eye[3], double height) {
    double block_ticks = std::max(kBlockTicks, kTicksPerSecond / module.setting("CPS")->float_val);
    click_ticks = kTicksPerSecond / module.setting("CPS")->high_val;
    int level = static_cast<int>(std::floor(ground_y + placing::kInset)) - 1;
    int highest = highest_layer(box[0][1]);
    bool stay = module.setting("Stay Level")->bool_val || !knocked;
    highest = stay ? std::min(highest, level) : highest;

    if(forward && level <= highest) {
        plan = plan_within({level, level, kLevelTicks}, block_ticks, box, eye, height);
    }

    if(!plan.ok && !safe) {
        plan = plan_within({0, highest, kSoonTicks}, block_ticks, box, eye, height);
    }
}

bool footing_ahead(JNIEnv* env, jobject self, jobject world) {
    return !edge::open_below(env, self, world, last_delta[0], last_delta[2], edge::Probe::Footprint);
}

void push_from_keys(JNIEnv* env, Motion& move) {
    double wish[2];

    if(!rotation::wish(env, view_yaw, wish)) {
        return;
    }

    bracing = bracing || wish[0] * move.speed[0] + wish[1] * move.speed[2] > 0.0;
    double len = std::max(std::hypot(wish[0], wish[1]), 1.0);
    move.push[0] = wish[0] / len * kKeyPush;
    move.push[2] = wish[1] / len * kKeyPush;
}

void think(JNIEnv* env, Module& module, jobject self, jobject world, const double box[2][3], const double delta[3], bool steady, bool grounded) {
    Motion move = motion_of(box, delta, steady, grounded);
    Mode mode = static_cast<Mode>(module.setting("Mode")->mode_index);
    double drop = module.setting("Fall Distance")->float_val;
    double lowest = mode == Mode::AnyFall ? std::min(peak_y - drop, move.feet[1] - kNextDrop) : 0.0;
    around.look(env, self, world, move.feet);
    placing::facing(env, self, look);
    view_yaw = rotation::active() ? rotation::camera_yaw() : look[0];
    view_ahead[0] = -std::sin(view_yaw / kDegrees);
    view_ahead[1] = std::cos(view_yaw / kDegrees);
    view_edge = std::cos(module.setting("FOV")->float_val / 2.0 / kDegrees);
    steering = walking(env);

    if(knocked && (bracing || !steady)) {
        push_from_keys(env, move);
    }

    forward = moving_forward(env, delta);
    pressed = Input::instance().held(env, "key.jump");
    bool chained = grounded ? leaps >= kChain && footing_ahead(env, self, world) : leaps > 0;
    hopping = forward && (pressed || chained);
    keeps_up = enough_clicks(module, delta);
    target = plan.cell;
    plan = Plan();
    safe = lands(move, std::max(lowest, 0.0));

    if(safe && !shaky) {
        report("ignored, ground below");
        return;
    }

    double height = eye_height(env, self);
    double eye[3];
    eye_at(move.feet, height, eye);

    if(steps.empty() || !anything_near(eye)) {
        report("nothing nearby");
        return;
    }

    choose(module, box, eye, height);
    settle_point(eye);
    safe = safe && !plan.ok;

    if(!plan.ok && !safe) {
        report("no block close enough to build from");
    }
}

bool in_sight(const double eye[3]) {
    double hit[3];

    return placing::look_hit(plan.face, eye, hit) && clear_sight(hit, eye);
}

bool turned_in_fov() {
    double off = rotation::active() ? rotation::sent_yaw() - rotation::camera_yaw() : 0.0;

    return std::cos(off / kDegrees) >= view_edge - placing::kInset;
}

move_input::Keys pressed_keys(JNIEnv* env) {
    Input& input = Input::instance();
    move_input::Keys keys;
    keys.forward = static_cast<float>(input.pressed(env, "key.forward") - input.pressed(env, "key.back"));
    keys.strafe = static_cast<float>(input.pressed(env, "key.left") - input.pressed(env, "key.right"));
    keys.jump = !jump_waits && (jump_owed || input.pressed(env, "key.jump") || input.held(env, "key.jump"));
    keys.sneak = input.pressed(env, "key.sneak");

    return keys;
}

void lock_keys(JNIEnv* env, jobject self) {
    move_input::Keys keys = pressed_keys(env);

    if(player::sprinting(env, self)) {
        keys.forward = 1.0f;
        keys.sneak = false;
    }

    if(keys.sneak) {
        keys.forward *= kSneakSlow;
        keys.strafe *= kSneakSlow;
    }

    move_input::hold(env, self, keys);
}

bool starting_sprint(JNIEnv* env, jobject self) {
    bool tapped_sprint = Input::instance().held(env, "key.sprint") && !sprint_down;

    return !player::sprinting(env, self) && (tapped_sprint || Input::instance().keys_moved());
}

void cancel_click(JNIEnv* env) {
    placing::drop_clicks(env);
    clicked = false;
    placed--;
    pace.wait(0);
}

bool changing_sprint(JNIEnv* env, jobject self) {
    bool sprinting = player::sprinting(env, self);
    bool losing = sprinting && player::against_wall(env, self);

    return losing || sprinting != had_sprint || starting_sprint(env, self);
}

void check_order(JNIEnv* env, jobject self, bool grounded) {
    bool sprinting = player::sprinting(env, self);

    if(clicked && sprinting != had_sprint) {
        wraith_log << "[Wraith] Clutch: sprint changed on a click tick sprint=" << sprinting << " ground=" << grounded << std::endl;
    }

    had_sprint = sprinting;
}

void aim_at_plan(JNIEnv* env, Module& module, jobject self, const double eye[3]) {
    double point[3];
    float yaw = 0.0f;
    float pitch = 0.0f;
    placing::face_point(plan.face, plan.spread, point);
    rotation::angles_to(plan.ready > 0 ? plan.eye : eye, point, yaw, pitch);
    float speed = module.setting("Rotation Speed")->float_val;
    bool rushing = knocked || slipped || standing;
    rotation::aim(env, self, yaw, pitch, speed, speed, rushing ? kSnap : rotation::kPlace, true, true);
}

void aim_back(JNIEnv* env, Module& module, jobject self) {
    float speed = module.setting("Rotation Speed")->float_val;
    rotation::aim(env, self, rotation::camera_yaw(), rotation::camera_pitch(), speed, speed, rotation::kPlace, true, true);
}

void act(JNIEnv* env, Module& module, jobject self, const double box[2][3]) {
    bool landing = hopping && safe && !shaky;
    bool between_blocks = !landing && (lost_ticks < kLostTicks || shaky || (standing && !safe));

    if(!knocked) {
        rotation::straighten(last_delta);
    }

    if(bracing) {
        rotation::brake(last_delta);
    }

    if(!plan.ok && between_blocks) {
        rotation::hold();
    }

    if(landing && rotation::active()) {
        aim_back(env, module, self);
    }

    if(!plan.ok || !placing::hold_block(env, self)) {
        return;
    }

    double feet[3] = {(box[0][0] + box[1][0]) / 2.0, box[0][1], (box[0][2] + box[1][2]) / 2.0};
    double eye[3];
    eye_at(feet, eye_height(env, self), eye);

    aim_at_plan(env, module, self, eye);
    returning = true;

    if(!clicked && pace.due() && !changing_sprint(env, self) && turned_in_fov() && in_sight(eye)) {
        clicked = true;
        placed++;
        placing::click(env);
        const Setting& cps = *module.setting("CPS");
        pace.follow(knocked ? cps.high_val : random_in_range(cps));
    }
}

void override_key(JNIEnv* env, const char* name, bool on, bool down, bool& overriding) {
    Input& input = Input::instance();
    jobject key = input.keybind(name);

    if(on && key) {
        input.set_keybind_down(env, key, down);
        overriding = true;
        return;
    }

    if(overriding) {
        input.release_keybind(env, name);
    }

    overriding = false;
}

void free_keys(JNIEnv* env) {
    move_input::release(env);
    click_lock::release(env);
    jump_waits = false;
    jump_owed = false;
    input_locked = false;
    override_key(env, "key.sprint", false, false, sprint_held);
    sprint_zoom::release();
    returning = false;
    ran = false;
}

void block_own_clicks(JNIEnv* env) {
    if(active || returning || ran || !combo.due()) {
        click_lock::take(env);
        return;
    }

    click_lock::release(env);
}

void keep_sprint_ours(JNIEnv* env, jobject self) {
    if(active || returning) {
        echo.wait(kEchoMs);
    }

    own_sprint::keep(env, own_sprint::ready(env, self) && !echo.due());
}

void steady_zoom(JNIEnv* env, jobject self) {
    if(!ran) {
        sprint_zoom::release();
        return;
    }

    sprint_zoom::hold(env, self);
}

void settle_keys(JNIEnv* env, jobject self) {
    jobject screen = Game::instance().current_screen(env);

    input_locked = !screen && (clicked || jump_waits || jump_owed);

    if(input_locked) {
        lock_keys(env, self);
    }

    if(!input_locked) {
        move_input::release(env);
    }

    jni_util::drop(env, {screen});
}

void square_up(JNIEnv* env, Module& module, jobject self, jobject world, bool grounded, bool jumping) {
    bool walking_on = Input::instance().held(env, "key.forward");
    float off = rotation::active() ? std::fabs(rotation::wrap(rotation::sent_yaw() - rotation::camera_yaw())) : 0.0f;
    returning = returning && walking_on && off > kSquare;
    bool finished = returning && !plan.ok && (!active || safe);
    bool leaping = jumping || leaps > 0;
    jump_waits = finished && keeps_up && grounded && leaping && ground_ticks <= kSquareTicks && footing_ahead(env, self, world);
    jump_owed = grounded && (jump_owed || ((jump_waits || input_locked) && jumping));

    if(finished && grounded) {
        aim_back(env, module, self);
    }

    ran = ran && walking_on;
    bool lost_sprint = ran && off < kSprintable && !player::sprinting(env, self);
    bool turned = (active || returning) && off >= kTurned;
    bool resting = (clicked || turned || (active && plan.ok)) && !player::sprinting(env, self);
    override_key(env, "key.sprint", lost_sprint || resting, !resting, sprint_held);
    ran = ran && (active || returning || lost_sprint);
}

void fall(JNIEnv* env, Module& module, jobject self, jobject world, const double box[2][3], const double delta[3], bool grounded) {
    bool steady = grounded || free_falling(delta);
    unsteady = steady ? 0 : unsteady + 1;
    knocked = knocked || player::hurt_time(env, self) > 0;
    peak_y = grounded ? box[0][1] : std::max(peak_y, box[0][1]);
    air_ticks = grounded ? 0 : air_ticks + 1;
    bool dropping = knocked || slipping || air_ticks >= kJumpTicks || box[0][1] < ground_y - placing::kInset;

    if(active && unsteady >= kUnsteadyTicks) {
        stop(env, self);
        return;
    }

    bool fresh_hit = knocked && unsteady == 1;

    if(!active && !(dropping && (steady || fresh_hit))) {
        return;
    }

    think(env, module, self, world, box, delta, steady, grounded);
    lost_ticks = plan.ok ? 0 : lost_ticks + 1;
}

void track_leaps(bool jumping, bool grounded, double rise) {
    ground_ticks = grounded ? ground_ticks + 1 : 0;
    bool left_ground = was_grounded && !grounded;
    bool chained = leaps >= kChain;

    if(left_ground && rise > kLeapRise) {
        leaps = tapped ? leaps + 1 : 1;
        tapped = false;
    }

    tapped = tapped || (!grounded && !jumping);

    if((left_ground && rise <= 0.0) || (!jumping && ground_ticks > kTapTicks)) {
        leaps = 0;
    }

    stalled = grounded && chained && leaps == 0;
}

bool stepped_off(JNIEnv* env, jobject self, jobject world) {
    return edge::open_below(env, self, world, 0.0, 0.0, edge::Probe::Footprint);
}

void update(JNIEnv* env, Module& module, bool playing) {
    jobject self = module.enabled && playing ? Game::instance().local_player(env) : nullptr;
    jobject world = self ? player::world(env) : nullptr;
    double box[2][3];
    double position[3];
    double before[3];
    bool known = world && edge::ready(env, self, world) && player::bounds(env, self, box[0], box[1])
        && world_render::position(env, self, 1.0f, position) && world_render::position(env, self, 0.0f, before);

    if(!known) {
        stop(env, self);
        free_keys(env);
        own_sprint::keep(env, false);
        ground_y = kNoGround;
        peak_y = 0.0;
        jni_util::drop(env, {world, self});
        return;
    }

    double delta[3] = {position[0] - before[0], position[1] - before[1], position[2] - before[2]};
    bool grounded = player::on_ground(env, self);
    bool ticked = !std::equal(position, position + 3, last_position);

    bool jumping = Input::instance().held(env, "key.jump");

    if(slipped && jumping) {
        stop(env, self);
    }

    if(ticked) {
        check_order(env, self, grounded);
        clicked = false;
        sprint_down = Input::instance().held(env, "key.sprint");
        track_leaps(jumping, grounded, delta[1]);
        slipping = grounded && !active && !jumping && (stalled || stepped_off(env, self, world));
    }

    if(ticked && (active || slipping || !grounded)) {
        fall(env, module, self, world, box, delta, grounded);
    }

    if(active && grounded && !standing) {
        standing = true;
        stand.wait(kStandMs);
    }

    standing = standing && grounded;
    bracing = bracing && !grounded;

    if(active && knocked) {
        combo.wait(kReadyMs);
    }

    if(grounded && !slipping && (!active || safe || stand.due())) {
        stop(env, self);
        ground_y = box[0][1];
        peak_y = ground_y;
        knocked = false;
        unsteady = 0;
        air_ticks = 0;
        reported = false;
        plan = Plan();
    }

    if(ticked) {
        remember(position, delta);
        last_slip = was_grounded ? kGroundSlip : kAirSlip;
        was_grounded = grounded;
    }

    if(!active && plan.ok) {
        begin(env, self);
    }

    if(!active && grounded && !combo.due()) {
        rotation::hold();
    }

    block_own_clicks(env);

    if(active) {
        act(env, module, self, box);
    }

    if(clicked && starting_sprint(env, self)) {
        cancel_click(env);
    }

    square_up(env, module, self, world, grounded, jumping);
    settle_keys(env, self);
    keep_sprint_ours(env, self);
    steady_zoom(env, self);

    jni_util::drop(env, {world, self});
}
}
}
